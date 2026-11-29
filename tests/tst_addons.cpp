#include "AddonTestUtil.h"
#include "addons/AddonRegistry.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QVersionNumber>

using namespace ecusim;

namespace {
const QVersionNumber kApp(0, 5, 0);

/// RFC 7386 JSON merge patch: objects merge, null removes, anything else replaces.
QJsonValue mergePatch(const QJsonValue &target, const QJsonValue &patch)
{
    if (patch.isUndefined())
        return target; // no patch for this part of the package
    if (!patch.isObject())
        return patch;
    QJsonObject result = target.isObject() ? target.toObject() : QJsonObject();
    const QJsonObject p = patch.toObject();
    for (auto it = p.begin(); it != p.end(); ++it) {
        if (it.value().isNull())
            result.remove(it.key());
        else
            result[it.key()] = mergePatch(result.value(it.key()), it.value());
    }
    return result;
}

QByteArray conformanceBytes(const QString &content)
{
    if (content == QLatin1String("@glb"))
        return addonTestGlb();
    if (content == QLatin1String("@glb-v1"))
        return addonTestGlb(1);
    if (content == QLatin1String("@glb-truncated"))
        return addonTestGlb(2, 64);
    return content.toUtf8();
}
} // namespace

class tst_Addons : public QObject
{
    Q_OBJECT
private slots:
    void conformance_data();
    void conformance();
    void discoveryIntegrityAndRemoval();
    void uninstallDiscardsAFinishedScan();
    void rejectsIncompatibleApplicationVersions();
    void rejectsUnsafeAndUndeclaredContent();
    void lessonMetadataIsReadOnce();
    void digestsAreCachedUntilAFileChanges();
    void detectsInstallUpdateAndUninstallWhileRunning();
    void installerCanReplaceAWatchedPackage();
    void noChangeSignalWithoutAChange();
    void duplicateVehiclesDisableBothPackages();
    void missingFolderIsNotCreated();
};

// The cases tests/test_addon_packaging.py runs against the packager, here against the registry.
void tst_Addons::conformance_data()
{
    QTest::addColumn<QJsonObject>("testCase");
    QFile file(QStringLiteral(ECUSIM_ADDON_CONFORMANCE));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonObject document = QJsonDocument::fromJson(file.readAll()).object();
    for (const QJsonValue &value : document.value(QLatin1String("cases")).toArray()) {
        QJsonObject testCase = value.toObject();
#ifdef Q_OS_WIN
        if (testCase.value(QLatin1String("skipOnWindows")).toBool())
            continue;
#endif
        testCase[QStringLiteral("base")] = document.value(QLatin1String("base"));
        QTest::newRow(qPrintable(testCase.value(QLatin1String("name")).toString())) << testCase;
    }
}

void tst_Addons::conformance()
{
    QFETCH(QJsonObject, testCase);
    const QJsonObject base = testCase.value(QLatin1String("base")).toObject();
    QJsonObject manifest = mergePatch(base.value(QLatin1String("manifest")), testCase.value(QLatin1String("manifest"))).toObject();
    if (testCase.contains(QLatin1String("vehicle")) && !manifest.value(QLatin1String("vehicles")).toArray().isEmpty()) {
        QJsonArray vehicles = manifest.value(QLatin1String("vehicles")).toArray();
        vehicles[0] = mergePatch(vehicles.at(0), testCase.value(QLatin1String("vehicle")));
        manifest[QStringLiteral("vehicles")] = vehicles;
    }
    const QJsonObject lesson = mergePatch(base.value(QLatin1String("lesson")), testCase.value(QLatin1String("lesson"))).toObject();
    QJsonObject files = mergePatch(base.value(QLatin1String("files")), testCase.value(QLatin1String("files"))).toObject();

    QTemporaryDir root;
    const QString id = manifest.value(QLatin1String("id")).toString();
    const QString directory = QDir(root.path()).filePath(AddonRegistry::validId(id) ? id : QStringLiteral("folder"));
    QDir().mkpath(directory);
    for (auto it = files.begin(); it != files.end(); ++it)
        writeAddonFile(directory, it.key(), conformanceBytes(it.value().toString()));
    writeAddonFile(directory, QStringLiteral("lessons/stand.json"), QJsonDocument(lesson).toJson());
    writeAddonManifest(directory, manifest);

    const InstalledAddon addon = AddonRegistry::readAddon(directory, kApp, nullptr);
    QVERIFY2(addon.valid() == testCase.value(QLatin1String("valid")).toBool(), qPrintable(addon.error));
}

void tst_Addons::discoveryIntegrityAndRemoval()
{
    QTemporaryDir root;
    AddonRegistry registry(root.path(), QStringLiteral("0.5.0"));
    QVERIFY(registry.initialScanPending());
    QVERIFY(registry.waitForScan());
    QVERIFY(!registry.initialScanPending());
    QCOMPARE(registry.installedCount(), 0);
    QVERIFY(QDir(root.path()).mkdir(QStringLiteral("unrelated-notes")));
    registry.rescan();
    QVERIFY(registry.waitForScan());
    QVERIFY(registry.addons().isEmpty());
    QVERIFY(!registry.uninstall(QStringLiteral("unrelated-notes")).isEmpty());
    QVERIFY(QDir(root.path()).exists(QStringLiteral("unrelated-notes")));
    const auto directory = writeAddonFixture(root.path(), "test-bike", "road-bike", "motorcycle");
    registry.rescan();
    QVERIFY(registry.waitForScan());
    QCOMPARE(registry.installedCount(), 1);
    QVERIFY(registry.vehicle("road-bike"));
    QCOMPARE(registry.vehicle("road-bike")->simulation, VehicleKind::Motorcycle);
    QVERIFY(registry.addons().first().licenseFile.endsWith(QLatin1String("LICENSE.txt")));
    QFile file(QDir(directory).filePath("model.glb"));
    QVERIFY(file.open(QIODevice::Append));
    file.write("tampered");
    file.close();
    registry.rescan();
    QVERIFY(registry.waitForScan());
    QCOMPARE(registry.installedCount(), 0);
    QVERIFY(!registry.vehicle("road-bike"));
    QVERIFY(registry.addons().first().error.contains("integrity"));
    QVERIFY(registry.uninstall("../escape").contains("Invalid"));
    QSignalSpy changes(&registry, &AddonRegistry::changed);
    QVERIFY(registry.uninstall("test-bike").isEmpty());
    QVERIFY(!QFileInfo::exists(directory));
    QVERIFY(!changes.isEmpty()); // removed from the catalog at once, not only after the next scan
    QVERIFY(registry.addons().isEmpty());
    QVERIFY(registry.waitForScan());
    QVERIFY(registry.addons().isEmpty());
}

void tst_Addons::uninstallDiscardsAFinishedScan()
{
    QTemporaryDir root;
    writeAddonFixture(root.path(), "test-bike", "road-bike", "motorcycle");
    AddonRegistry registry(root.path(), QStringLiteral("0.5.0"));
    QVERIFY(registry.waitForScan());
    QVERIFY(registry.vehicle("road-bike"));
    // A rescan finishes on its worker thread, but its result has not been delivered yet.
    registry.rescan();
    QVERIFY(registry.scanning());
    QThread::msleep(500);
    QVERIFY(registry.scanning());
    bool reappeared = false;
    connect(&registry, &AddonRegistry::changed, this, [&] { reappeared = reappeared || registry.vehicle("road-bike"); });
    QVERIFY(registry.uninstall("test-bike").isEmpty());
    QVERIFY(registry.waitForScan());
    QVERIFY2(!reappeared, "the result of a scan from before the removal was applied");
    QVERIFY(registry.addons().isEmpty());
}

void tst_Addons::rejectsIncompatibleApplicationVersions()
{
    QTemporaryDir root;
    const QString directory = writeAddonFixture(root.path(), "test-car", "road-car", "manual-car");
    QFile manifest(QDir(directory).filePath("addon.json"));
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    QJsonObject doc = QJsonDocument::fromJson(manifest.readAll()).object();
    manifest.close();
    doc.remove(QStringLiteral("files"));
    doc["minAppVersion"] = "0.6.0";
    writeAddonManifest(directory, doc);
    QVERIFY(AddonRegistry::readAddon(directory, kApp, nullptr).error.contains("0.6.0 or later"));
    doc.remove(QStringLiteral("minAppVersion"));
    doc["maxAppVersion"] = "0.4.9";
    writeAddonManifest(directory, doc);
    QVERIFY(AddonRegistry::readAddon(directory, kApp, nullptr).error.contains("up to 0.4.9"));
    doc["maxAppVersion"] = "0.5.0"; // inclusive
    writeAddonManifest(directory, doc);
    QVERIFY(AddonRegistry::readAddon(directory, kApp, nullptr).valid());
}

void tst_Addons::rejectsUnsafeAndUndeclaredContent()
{
    QVERIFY(!AddonRegistry::validId(QStringLiteral("con")));
    QVERIFY(!AddonRegistry::validId(QStringLiteral("lpt1")));
    QTemporaryDir root;
    const QString directory = writeAddonFixture(root.path(), "test-car", "road-car", "manual-car");
    QFile manifest(QDir(directory).filePath("addon.json"));
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    auto doc = QJsonDocument::fromJson(manifest.readAll()).object();
    manifest.close();
    auto files = doc.value("files").toArray();
    auto first = files.at(0).toObject();
    first["path"] = "../outside.glb";
    files[0] = first;
    doc["files"] = files;
    QVERIFY(manifest.open(QIODevice::WriteOnly | QIODevice::Truncate));
    manifest.write(QJsonDocument(doc).toJson());
    manifest.close();
    QVERIFY(AddonRegistry::readAddon(directory, kApp, nullptr).error.contains("Unsafe"));
    writeAddonFixture(root.path(), "test-car", "road-car", "manual-car");
    writeAddonFile(directory, QStringLiteral("plugin.js"), "throw new Error('must never run')");
    QVERIFY(AddonRegistry::readAddon(directory, kApp, nullptr).error.contains("Undeclared"));
}

void tst_Addons::lessonMetadataIsReadOnce()
{
    QTemporaryDir root;
    const QString directory = writeAddonFixture(root.path(), "lesson-pack", "lesson-bike", "motorcycle", addonTestGlb(), true);
    const InstalledAddon addon = AddonRegistry::readAddon(directory, kApp, nullptr);
    QVERIFY2(addon.valid(), qPrintable(addon.error));
    const AddonLesson &lesson = addon.vehicles.first().lessons.first();
    QCOMPARE(lesson.name, QStringLiteral("Packaged lesson for lesson-bike"));
    QCOMPARE(lesson.simulations, QStringList{QStringLiteral("motorcycle")});
    QCOMPARE(lesson.steps, 2);
    QVERIFY(lesson.path.endsWith(QLatin1String("lessons/packaged.json")));
}

void tst_Addons::digestsAreCachedUntilAFileChanges()
{
    QTemporaryDir root;
    // A 64 MB model: hashing it is measurable, the cached lookup is not.
    const QByteArray model = addonTestGlb(2, 0, 64 * 1024 * 1024);
    const QString directory = writeAddonFixture(root.path(), "large-pack", "large-car", "manual-car", model);
    DigestCache cache;
    QVERIFY(AddonRegistry::readAddon(directory, kApp, &cache).valid());
    const QString modelPath = QDir(directory).filePath(QStringLiteral("model.glb"));
    QVERIFY(cache.contains(modelPath));
    cache[modelPath].sha256 = QString(64, QLatin1Char('0')); // a cached digest is trusted as is
    QVERIFY(!AddonRegistry::readAddon(directory, kApp, &cache).valid());
    cache.clear();
    QVERIFY(AddonRegistry::readAddon(directory, kApp, &cache).valid());
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < 20; ++i)
        QVERIFY(AddonRegistry::readAddon(directory, kApp, &cache).valid());
    QVERIFY2(timer.elapsed() < 2000, "cached validation must not rehash the model");
    // A changed file (new size) is hashed again and fails its inventory entry.
    QFile file(modelPath);
    QVERIFY(file.open(QIODevice::Append));
    file.write("x");
    file.close();
    QVERIFY(AddonRegistry::readAddon(directory, kApp, &cache).error.contains("integrity"));
}

void tst_Addons::detectsInstallUpdateAndUninstallWhileRunning()
{
    QTemporaryDir root;
    AddonRegistry registry(root.path(), QStringLiteral("0.5.0"));
    QVERIFY(registry.waitForScan());
    QSignalSpy changes(&registry, &AddonRegistry::changed);
    writeAddonFixture(root.path(), "new-bike", "another-bike", "motorcycle");
    QTRY_COMPARE_WITH_TIMEOUT(registry.installedCount(), 1, 10000);
    QVERIFY(changes.count() > 0);
    const QString revision = registry.vehicle("another-bike")->revision;
    writeAddonFixture(root.path(), "new-bike", "another-bike", "motorcycle", addonTestGlb(), true); // update in place
    QTRY_VERIFY_WITH_TIMEOUT(registry.vehicle("another-bike") && registry.vehicle("another-bike")->revision != revision, 10000);
    QCOMPARE(registry.vehicle("another-bike")->lessons.size(), 1);
    QVERIFY(QDir(QDir(root.path()).filePath("new-bike")).removeRecursively());
    QTRY_COMPARE_WITH_TIMEOUT(registry.installedCount(), 0, 10000);
}

void tst_Addons::installerCanReplaceAWatchedPackage()
{
    // What the installers do while the app runs: move the package aside, publish the new one
    // by rename, delete the old one. Watching must not hold the folder (Windows handles).
    QTemporaryDir root;
    const QString target = writeAddonFixture(root.path(), "swap", "swap-bike", "motorcycle");
    AddonRegistry registry(root.path(), QStringLiteral("0.5.0"));
    QVERIFY(registry.waitForScan());
    const QString revision = registry.vehicle("swap-bike")->revision;
    QTemporaryDir staging(QDir(root.path()).filePath(QStringLiteral(".install-swap.XXXXXX")));
    staging.setAutoRemove(false);
    const QString published = writeAddonFixture(staging.path(), "swap", "swap-bike", "motorcycle", addonTestGlb(), true);
    const QString backup = QDir(root.path()).filePath(QStringLiteral(".backup-swap"));
    QVERIFY(QDir().rename(target, backup));
    QVERIFY(QDir().rename(published, target));
    QVERIFY(QDir(backup).removeRecursively());
    QVERIFY(QDir(staging.path()).removeRecursively());
    QTRY_VERIFY_WITH_TIMEOUT(registry.vehicle("swap-bike") && registry.vehicle("swap-bike")->revision != revision, 10000);
    QCOMPARE(registry.vehicle("swap-bike")->lessons.size(), 1);
}

void tst_Addons::noChangeSignalWithoutAChange()
{
    QTemporaryDir root;
    writeAddonFixture(root.path(), "steady", "steady-bike", "motorcycle");
    AddonRegistry registry(root.path(), QStringLiteral("0.5.0"));
    QSignalSpy changes(&registry, &AddonRegistry::changed);
    QVERIFY(registry.waitForScan());
    QCOMPARE(changes.count(), 1); // the first scan always reports
    registry.rescan();
    QVERIFY(registry.waitForScan());
    registry.rescan();
    QVERIFY(registry.waitForScan());
    QCOMPARE(changes.count(), 1); // refreshing an unchanged folder does not reset the app
}

void tst_Addons::duplicateVehiclesDisableBothPackages()
{
    QTemporaryDir root;
    writeAddonFixture(root.path(), "first", "same-id", "motorcycle");
    writeAddonFixture(root.path(), "second", "same-id", "manual-car");
    AddonRegistry registry(root.path(), QStringLiteral("0.5.0"));
    QVERIFY(registry.waitForScan());
    QCOMPARE(registry.installedCount(), 0);
    QCOMPARE(registry.addons().size(), 2);
    QVERIFY(!registry.vehicle("same-id"));
}

void tst_Addons::missingFolderIsNotCreated()
{
    QTemporaryDir root;
    const QString missing = QDir(root.path()).filePath(QStringLiteral("not-yet"));
    AddonRegistry registry(missing, QStringLiteral("0.5.0"));
    QVERIFY(registry.waitForScan());
    QVERIFY(!QFileInfo::exists(missing)); // scanning has no side effects
    writeAddonFixture(missing, "late", "late-bike", "motorcycle");
    QTRY_COMPARE_WITH_TIMEOUT(registry.installedCount(), 1, 10000); // the metadata poll notices it
}

QTEST_GUILESS_MAIN(tst_Addons)
#include "tst_addons.moc"
