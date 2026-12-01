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
#include <QScopeGuard>
#include <QThread>
#include <QVersionNumber>

#include <filesystem>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

using namespace ecusim;

namespace {
const QVersionNumber kApp(0, 5, 0);

/// RFC 7386 JSON merge patch: objects merge, null removes, anything else replaces. The string
/// "@null" sets a literal JSON null (merge patch alone cannot express one).
QJsonValue mergePatch(const QJsonValue &target, const QJsonValue &patch)
{
    if (patch.isUndefined())
        return target; // no patch for this part of the package
    if (patch == QJsonValue(QStringLiteral("@null")))
        return QJsonValue(QJsonValue::Null);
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
    const QByteArray minimal = R"({"asset":{"version":"2.0"},"scenes":[{}],"scene":0})";
    if (content == QLatin1String("@glb"))
        return addonTestGlb();
    if (content == QLatin1String("@glb-v1"))
        return addonTestGlb(1);
    if (content == QLatin1String("@glb-truncated"))
        return addonTestGlb(2, 64);
    if (content == QLatin1String("@glb-header-only"))
        return addonTestGlb().left(12).replace(8, 4, QByteArray("\x0c\0\0\0", 4));
    if (content == QLatin1String("@glb-bin-first"))
        return addonTestGlbWith(minimal, kGlbBin);
    if (content == QLatin1String("@glb-chunk-overrun"))
        return addonTestGlbWith(minimal, kGlbJson, {}, 2, 0, 8);
    if (content == QLatin1String("@glb-external-buffer"))
        return addonTestGlbWith(R"({"asset":{"version":"2.0"},"buffers":[{"uri":"model.bin","byteLength":4}]})");
    if (content == QLatin1String("@glb-with-bin"))
        return addonTestGlbWith(R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":4}]})", kGlbJson,
            QByteArray("\1\2\3\4", 4), 2, 0, 0, true);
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
    void rejectsHardLinkedContent();
    void verifiedReadsRefuseReplacedFiles();
    void digestsFollowTheManifest();
    void rejectedPackagesOfferNoLicense();
    void uninstallWaitsForARunningInstaller();
    void waitForScanHonoursItsTimeout();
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
    QVERIFY(AddonRegistry::validId(QStringLiteral("test-car")));
    QVERIFY(!AddonRegistry::validId(QStringLiteral("test-car\n")));
    QVERIFY(!AddonRegistry::validId(QStringLiteral("con\n")));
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
    // A digest with a trailing line feed is malformed, not merely a mismatch (PCRE2's "$"
    // would match before it; the packager and schema reject it).
    writeAddonFixture(root.path(), "test-car", "road-car", "manual-car");
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    doc = QJsonDocument::fromJson(manifest.readAll()).object();
    manifest.close();
    files = doc.value("files").toArray();
    first = files.at(0).toObject();
    first["sha256"] = first.value("sha256").toString() + QLatin1Char('\n');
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
    // Later reads keep trusting the digest the read stored: a rehash would replace the poisoned
    // value and pass. Checked by content, not elapsed time, which is unreliable on sanitizer runners.
    const QString digest = cache.value(modelPath).sha256;
    cache[modelPath].sha256 = QString(64, QLatin1Char('0'));
    for (int i = 0; i < 3; ++i)
        QVERIFY(!AddonRegistry::readAddon(directory, kApp, &cache).valid());
    QCOMPARE(cache.value(modelPath).sha256, QString(64, QLatin1Char('0')));
    cache[modelPath].sha256 = digest;
    QVERIFY(AddonRegistry::readAddon(directory, kApp, &cache).valid());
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

void tst_Addons::rejectsHardLinkedContent()
{
    // A hard link is another name for content that may live outside the package.
    QTemporaryDir root;
    const QString directory = writeAddonFixture(root.path(), "linked", "linked-bike", "motorcycle");
    QVERIFY(AddonRegistry::readAddon(directory, kApp, nullptr).valid());
    const QString outside = QDir(root.path()).filePath(QStringLiteral("outside.txt"));
    QVERIFY(QFile::copy(QDir(directory).filePath(QStringLiteral("LICENSE.txt")), outside));
    QVERIFY(QFile::remove(QDir(directory).filePath(QStringLiteral("LICENSE.txt"))));
    std::error_code error;
    std::filesystem::create_hard_link(outside.toStdWString(), QDir(directory).filePath(QStringLiteral("LICENSE.txt")).toStdWString(), error);
    QVERIFY2(!error, error.message().c_str());
    const InstalledAddon addon = AddonRegistry::readAddon(directory, kApp, nullptr);
    QVERIFY(!addon.valid());
    QVERIFY2(addon.error.contains(QStringLiteral("Hard-linked")), qPrintable(addon.error));
}

void tst_Addons::verifiedReadsRefuseReplacedFiles()
{
    QTemporaryDir root;
    const QByteArray model = addonTestGlb();
    const QString directory = writeAddonFixture(root.path(), "served", "served-bike", "motorcycle", model);
    const InstalledAddon addon = AddonRegistry::readAddon(directory, kApp, nullptr);
    QVERIFY2(addon.valid(), qPrintable(addon.error));
    const AddonVehicle &vehicle = addon.vehicles.first();
    QCOMPARE(vehicle.modelSha256, QString::fromLatin1(QCryptographicHash::hash(model, QCryptographicHash::Sha256).toHex()));
    QCOMPARE(AddonRegistry::readVerified(vehicle.modelPath, vehicle.modelSha256).value_or(QByteArray()), model);
    QVERIFY(!AddonRegistry::readVerified(vehicle.modelPath, vehicle.modelSha256, model.size() - 1)); // size limit
    QVERIFY(!AddonRegistry::readVerified(vehicle.modelPath, QStringLiteral("not a digest")));
    QVERIFY(!AddonRegistry::readVerified(vehicle.modelPath, vehicle.modelSha256 + QLatin1Char('\n')));
    // Same size, other bytes (what swapping the file after validation would serve): refused.
    QByteArray other = model;
    other[other.size() - 1] = 'x';
    writeAddonFile(directory, QStringLiteral("model.glb"), other);
    QVERIFY(!AddonRegistry::readVerified(vehicle.modelPath, vehicle.modelSha256));
}

void tst_Addons::digestsFollowTheManifest()
{
    // An update with a same-size file whose times are kept (the POSIX installer writes every
    // archive member with mtime 0) must be hashed again, not judged by the old digest.
    QTemporaryDir root;
    const QString directory = writeAddonFixture(root.path(), "same-size", "same-size-bike", "motorcycle");
    DigestCache cache;
    QVERIFY(AddonRegistry::readAddon(directory, kApp, &cache).valid());
    const QString license = QDir(directory).filePath(QStringLiteral("LICENSE.txt"));
    QFile file(license);
    QVERIFY(file.open(QIODevice::ReadWrite));
    const QDateTime modified = file.fileTime(QFileDevice::FileModificationTime);
    const QByteArray original = file.readAll();
    QByteArray changed = original;
    changed[0] = changed[0] == 'X' ? 'Y' : 'X';
    QVERIFY(file.seek(0));
    QCOMPARE(file.write(changed), changed.size());
    file.close();
    QVERIFY(file.open(QIODevice::ReadWrite));
    QVERIFY(file.setFileTime(modified, QFileDevice::FileModificationTime));
    file.close();
    // The new package's manifest lists the new digest: valid, although size and time are unchanged.
    QFile manifest(QDir(directory).filePath(QStringLiteral("addon.json")));
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    QJsonObject doc = QJsonDocument::fromJson(manifest.readAll()).object();
    manifest.close();
    doc.remove(QStringLiteral("files"));
    writeAddonManifest(directory, doc);
    const InstalledAddon updated = AddonRegistry::readAddon(directory, kApp, &cache);
    QVERIFY2(updated.valid(), qPrintable(updated.error));
}

void tst_Addons::rejectedPackagesOfferNoLicense()
{
    QTemporaryDir root;
    const QString directory = writeAddonFixture(root.path(), "no-license", "no-license-bike", "motorcycle");
    QFile manifest(QDir(directory).filePath(QStringLiteral("addon.json")));
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    QJsonObject doc = QJsonDocument::fromJson(manifest.readAll()).object();
    manifest.close();
    doc[QStringLiteral("licenseFile")] = QDir::toNativeSeparators(QDir::rootPath() + QStringLiteral("Windows/notepad.exe"));
    QVERIFY(manifest.open(QIODevice::WriteOnly | QIODevice::Truncate));
    manifest.write(QJsonDocument(doc).toJson());
    manifest.close();
    const InstalledAddon addon = AddonRegistry::readAddon(directory, kApp, nullptr);
    QVERIFY(!addon.valid());
    QVERIFY(addon.licenseFile.isEmpty()); // never a path outside the package to open
    // Failing later (a vehicle problem) does not leave one either.
    doc[QStringLiteral("licenseFile")] = QStringLiteral("LICENSE.txt");
    doc.remove(QStringLiteral("files"));
    QJsonArray vehicles = doc.value(QStringLiteral("vehicles")).toArray();
    QJsonObject vehicle = vehicles.first().toObject();
    vehicle[QStringLiteral("simulation")] = QStringLiteral("tractor");
    vehicles[0] = vehicle;
    doc[QStringLiteral("vehicles")] = vehicles;
    writeAddonManifest(directory, doc);
    QVERIFY(AddonRegistry::readAddon(directory, kApp, nullptr).licenseFile.isEmpty());
}

void tst_Addons::uninstallWaitsForARunningInstaller()
{
    QTemporaryDir root;
    const QString directory = writeAddonFixture(root.path(), "busy", "busy-bike", "motorcycle");
    AddonRegistry registry(root.path(), QStringLiteral("0.5.0"));
    QVERIFY(registry.waitForScan());
    QVERIFY(registry.vehicle("busy-bike"));
    {
        // What a running installer holds (scripts/package-addon.py).
#ifdef Q_OS_WIN
        const QString name = AddonRegistry::installMutexName(QStringLiteral("busy"));
        const HANDLE installer = CreateMutexW(nullptr, FALSE, reinterpret_cast<LPCWSTR>(name.utf16()));
        QVERIFY(installer);
        const auto release = qScopeGuard([&] { CloseHandle(installer); });
#else
        const QString lock = QDir(root.path()).filePath(QStringLiteral(".lock-busy"));
        QVERIFY(QDir().mkdir(lock));
        writeAddonFile(lock, QStringLiteral("pid"), QByteArray::number(::getppid()) + '\n'); // a live process
        const auto release = qScopeGuard([&] { QDir(lock).removeRecursively(); });
#endif
        QVERIFY(registry.uninstall(QStringLiteral("busy")).contains(QStringLiteral("installer")));
        QVERIFY(QFileInfo::exists(directory));
    }
#ifndef Q_OS_WIN
    // A lock whose process is gone (installer killed) is stale and replaced.
    const QString lock = QDir(root.path()).filePath(QStringLiteral(".lock-busy"));
    QVERIFY(QDir().mkdir(lock));
    writeAddonFile(lock, QStringLiteral("pid"), QByteArray("999999999\n"));
#endif
    QVERIFY(registry.uninstall(QStringLiteral("busy")).isEmpty());
    QVERIFY(!QFileInfo::exists(directory));
    QVERIFY(!QFileInfo::exists(QDir(root.path()).filePath(QStringLiteral(".lock-busy")))); // released
}

void tst_Addons::waitForScanHonoursItsTimeout()
{
    QTemporaryDir root;
    // Large enough that hashing takes clearly longer than the timeout below.
    writeAddonFixture(root.path(), "slow", "slow-car", "manual-car", addonTestGlb(2, 0, 64 * 1024 * 1024));
    AddonRegistry registry(root.path(), QStringLiteral("0.5.0"));
    QElapsedTimer timer;
    timer.start();
    const bool finished = registry.waitForScan(1);
    QVERIFY(timer.elapsed() < 1000); // returned at the deadline, not when hashing completed
    if (!finished)
        QVERIFY(registry.scanning());
    QVERIFY(registry.waitForScan());
    QCOMPARE(registry.installedCount(), 1);
}

QTEST_GUILESS_MAIN(tst_Addons)
#include "tst_addons.moc"
