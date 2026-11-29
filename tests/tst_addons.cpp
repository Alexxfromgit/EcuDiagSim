#include "AddonTestUtil.h"
#include "addons/AddonRegistry.h"
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace ecusim;
class tst_Addons : public QObject
{
    Q_OBJECT
private slots:
    void discoveryIntegrityAndRemoval();
    void rejectsUnsafeAndIncompatiblePackages();
    void detectsInstallAndUninstallWhileRunning();
    void duplicateVehiclesDisableBothPackages();
};

void tst_Addons::discoveryIntegrityAndRemoval()
{
    QTemporaryDir root;
    AddonRegistry registry(root.path(), QStringLiteral("0.4.0"));
    QCOMPARE(registry.installedCount(), 0);
    QVERIFY(QDir(root.path()).mkdir(QStringLiteral("unrelated-notes")));
    registry.rescan();
    QVERIFY(registry.addons().isEmpty());
    QVERIFY(!registry.uninstall(QStringLiteral("unrelated-notes")).isEmpty());
    QVERIFY(QDir(root.path()).exists(QStringLiteral("unrelated-notes")));
    const auto directory = writeAddonFixture(root.path(), "test-bike", "road-bike", "motorcycle");
    registry.rescan();
    QCOMPARE(registry.installedCount(), 1);
    QVERIFY(registry.vehicle("road-bike"));
    QCOMPARE(registry.vehicle("road-bike")->simulation, VehicleProfile::Motorcycle);
    QFile file(QDir(directory).filePath("model.glb"));
    QVERIFY(file.open(QIODevice::Append)); file.write("tampered"); file.close();
    registry.rescan();
    QCOMPARE(registry.installedCount(), 0);
    QVERIFY(!registry.vehicle("road-bike"));
    QVERIFY(registry.addons().first().error.contains("integrity"));
    QVERIFY(registry.uninstall("../escape").contains("Invalid"));
    QVERIFY(registry.uninstall("test-bike").isEmpty());
    QVERIFY(!QFileInfo::exists(directory));
}

void tst_Addons::rejectsUnsafeAndIncompatiblePackages()
{
    QVERIFY(!AddonRegistry::validId(QStringLiteral("con")));
    QVERIFY(!AddonRegistry::validId(QStringLiteral("lpt1")));
    QTemporaryDir root;
    const QString directory = writeAddonFixture(root.path(), "test-car", "road-car", "manual-car");
    AddonRegistry old(root.path(), QStringLiteral("0.3.0"));
    QCOMPARE(old.installedCount(), 0);
    QVERIFY(old.addons().first().error.contains("requires"));
    QFile manifest(QDir(directory).filePath("addon.json"));
    QVERIFY(manifest.open(QIODevice::ReadOnly)); auto doc = QJsonDocument::fromJson(manifest.readAll()).object(); manifest.close();
    auto files = doc.value("files").toArray(); auto first = files.at(0).toObject(); first["path"] = "../outside.glb"; files[0] = first; doc["files"] = files;
    QVERIFY(manifest.open(QIODevice::WriteOnly | QIODevice::Truncate)); manifest.write(QJsonDocument(doc).toJson()); manifest.close();
    AddonRegistry registry(root.path(), QStringLiteral("0.4.0"));
    QCOMPARE(registry.installedCount(), 0);
    QVERIFY(registry.addons().first().error.contains("Unsafe"));
    writeAddonFixture(root.path(), "test-car", "road-car", "manual-car");
    QFile executable(QDir(directory).filePath("plugin.js"));
    QVERIFY(executable.open(QIODevice::WriteOnly)); executable.write("throw new Error('must never run')"); executable.close();
    registry.rescan();
    QCOMPARE(registry.installedCount(), 0);
    QVERIFY(registry.addons().first().error.contains("Undeclared"));
}

void tst_Addons::detectsInstallAndUninstallWhileRunning()
{
    QTemporaryDir root;
    AddonRegistry registry(root.path(), QStringLiteral("0.4.0"));
    QSignalSpy changes(&registry, &AddonRegistry::changed);
    writeAddonFixture(root.path(), "new-bike", "another-bike", "motorcycle");
    QTRY_COMPARE(registry.installedCount(), 1);
    QVERIFY(changes.count() > 0);
    QVERIFY(QDir(QDir(root.path()).filePath("new-bike")).removeRecursively());
    QTRY_COMPARE(registry.installedCount(), 0);
}

void tst_Addons::duplicateVehiclesDisableBothPackages()
{
    QTemporaryDir root;
    writeAddonFixture(root.path(), "first", "same-id", "motorcycle");
    writeAddonFixture(root.path(), "second", "same-id", "manual-car");
    AddonRegistry registry(root.path(), QStringLiteral("0.4.0"));
    QCOMPARE(registry.installedCount(), 0);
    QCOMPARE(registry.addons().size(), 2);
    QVERIFY(!registry.vehicle("same-id"));
}
QTEST_GUILESS_MAIN(tst_Addons)
#include "tst_addons.moc"
