#include "TestUtil.h"
#include "AddonTestUtil.h"
#include "addons/AddonRegistry.h"
#include "vehicle/VehicleProfile.h"
#include "sim/ScenarioRunner.h"

#include <QJsonDocument>
#include <QTemporaryDir>

using namespace ecusim;

namespace {
QJsonObject honda()
{
    QFile file(QStringLiteral(ECUSIM_SOURCE_DIR "/addons/honda-accord-cu2/profile.json"));
    if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot read Honda profile fixture");
    return QJsonDocument::fromJson(file.readAll()).object();
}
}

class tst_VehicleData : public QObject
{
    Q_OBJECT
private slots:
    void profileDrivesPlantAndSensors();
    void automaticStopsAtFifth();
    void fullTankSurvivesBusAndObd();
    void invalidProfiles_data();
    void invalidProfiles();
    void registryRequiresSchemaTwo();
    void personalBaselineLesson();
};

void tst_VehicleData::profileDrivesPlantAndSensors()
{
    QString error;
    const auto profile = VehicleProfile::parse(honda(), VehicleKind::AutomaticCar, &error);
    QVERIFY2(profile, qPrintable(error));
    VehicleConfig config;
    config.setProfile(profile);
    const auto withEquipment = config.united(VehicleConfig::fromIds({QStringLiteral("srs")}));
    QVERIFY(withEquipment.profile() == profile);
    QVERIFY(withEquipment.has(Equipment::Srs));
    Simulation sim(withEquipment);
    QCOMPARE(sim.vehicle().params().displacementL, 2.354);
    QCOMPARE(sim.vehicle().tankLitres(), 65.0);
    QCOMPARE(sim.sensors().fls.config().physMax, 65.0);
    QCOMPARE(sim.vehicle().params().gearCount, 5);
    QCOMPARE(sim.vehicle().gearRatio(5), .566);
    QCOMPARE(sim.vehicle().gearRatio(6), 0.0);
    QCOMPARE(sim.vehicle().gearRatio(-1), 2.0);
    sim.vehicle().setFuelLevel(100);
    QCOMPARE(sim.vehicle().fuelLevel(), 65.0);
    sim.driver().selector = Selector::D;
    sim.vehicle().gearCmd = 6;
    sim.step();
    QCOMPARE(sim.vehicle().engagedGear(), 5);
    VehicleConfig original;
    Simulation sedan(original);
    QCOMPARE(sedan.vehicle().tankLitres(), 55.0);
    QCOMPARE(sedan.vehicle().params().gearCount, 6);
    config.setKind(VehicleKind::Motorcycle);
    QVERIFY(!config.profile());
    QCOMPARE(config.parameters().tankL, 15.0);
    config.setProfile(profile); // a car profile must not leak into a motorcycle
    QVERIFY(!config.profile());
}

void tst_VehicleData::automaticStopsAtFifth()
{
    QString error;
    VehicleConfig config;
    config.setProfile(VehicleProfile::parse(honda(), VehicleKind::AutomaticCar, &error));
    QVERIFY2(config.profile(), qPrintable(error));
    Simulation sim(config);
    testutil::startEngine(sim);
    sim.driver().selector = Selector::D;
    sim.driver().throttlePedal = .7;
    bool fifth = false;
    for (int i = 0; i < 600; ++i) {
        sim.run(100);
        QVERIFY(sim.vehicle().engagedGear() <= 5);
        QVERIFY(sim.signal(QStringLiteral("CurrentGear")) <= 5);
        fifth |= sim.vehicle().engagedGear() == 5;
    }
    QVERIFY(fifth);
}

void tst_VehicleData::fullTankSurvivesBusAndObd()
{
    QString error;
    VehicleConfig config;
    config.setProfile(VehicleProfile::parse(honda(), VehicleKind::AutomaticCar, &error));
    QVERIFY2(config.profile(), qPrintable(error));
    Simulation sim(config);
    sim.vehicle().setFuelLevel(65);
    sim.driver().ignition = Ignition::On;
    sim.run(1500);
    QCOMPARE(sim.signal(QStringLiteral("FuelLevel")), 63.75);
    QCOMPARE(sim.signal(QStringLiteral("FuelLevelExtended")), 65.0);
    QCOMPARE(sim.ipc().state().fuelLevel, 65.0);
    QCOMPARE(testutil::ask(sim, DiagId::EcmRequest, "01 2F"), testutil::hex("41 2F FF"));
}

void tst_VehicleData::personalBaselineLesson()
{
    QString error;
    VehicleConfig config;
    config.setProfile(VehicleProfile::parse(honda(), VehicleKind::AutomaticCar, &error));
    QVERIFY2(config.profile(), qPrintable(error));
    Simulation sim(config);
    QVERIFY2(sim.scenario().loadFile(QStringLiteral(ECUSIM_SOURCE_DIR
        "/addons/honda-accord-cu2/lessons/01-profile-baseline.json"), &error), qPrintable(error));
    sim.scenario().start();
    QVERIFY(sim.runUntil([&] { return sim.scenario().finished(); }, 30000));
    QCOMPARE(sim.scenario().state(), ScenarioRunner::State::Passed);
}

void tst_VehicleData::invalidProfiles_data()
{
    QTest::addColumn<QString>("field");
    QTest::addColumn<QJsonValue>("value");
    QTest::newRow("negative tank") << QStringLiteral("tankL") << QJsonValue(-1);
    QTest::newRow("boolean displacement") << QStringLiteral("displacementL") << QJsonValue(true);
    QTest::newRow("unknown field") << QStringLiteral("firmware") << QJsonValue(1);
    QTest::newRow("too small tank for starting fuel") << QStringLiteral("tankL") << QJsonValue(20);
    QTest::newRow("redline below torque peak") << QStringLiteral("redlineRpm") << QJsonValue(4000);
    QTest::newRow("seven ratios") << QStringLiteral("ratios") << QJsonValue(QJsonArray{7, 6, 5, 4, 3, 2, 1});
    QTest::newRow("non-decreasing ratios") << QStringLiteral("ratios") << QJsonValue(QJsonArray{3, 3, 1});
    QTest::newRow("zero ratio") << QStringLiteral("ratios") << QJsonValue(QJsonArray{3, 0});
}

void tst_VehicleData::invalidProfiles()
{
    QFETCH(QString, field);
    QFETCH(QJsonValue, value);
    auto json = honda();
    auto parameters = json.value(QStringLiteral("parameters")).toObject();
    auto record = parameters.value(QStringLiteral("tankL")).toObject();
    record[QStringLiteral("value")] = value;
    parameters[field] = record;
    json[QStringLiteral("parameters")] = parameters;
    QString error;
    QVERIFY(!VehicleProfile::parse(json, VehicleKind::AutomaticCar, &error));
    QVERIFY(!error.isEmpty());
}

void tst_VehicleData::registryRequiresSchemaTwo()
{
    QTemporaryDir root;
    const auto directory = writeAddonFixture(root.path(), "test-profile", "test-car", "automatic-car");
    QFile file(QDir(directory).filePath(QStringLiteral("addon.json")));
    QVERIFY(file.open(QIODevice::ReadOnly));
    auto manifest = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    auto vehicles = manifest.value(QStringLiteral("vehicles")).toArray();
    auto vehicle = vehicles.at(0).toObject();
    vehicle[QStringLiteral("profile")] = QStringLiteral("profile.json");
    vehicles[0] = vehicle;
    manifest[QStringLiteral("vehicles")] = vehicles;
    writeAddonFile(directory, QStringLiteral("profile.json"), QJsonDocument(honda()).toJson());
    writeAddonManifest(directory, manifest);
    QVERIFY(!AddonRegistry::readAddon(directory, QVersionNumber(0, 4, 0), nullptr).valid());
    manifest[QStringLiteral("schemaVersion")] = 2;
    writeAddonManifest(directory, manifest);
    const auto addon = AddonRegistry::readAddon(directory, QVersionNumber(0, 4, 0), nullptr);
    QVERIFY2(addon.valid(), qPrintable(addon.error));
    QVERIFY(addon.vehicles.first().profile);
    // Source evidence is required, not just numerically valid overrides.
    auto json = honda();
    json[QStringLiteral("sources")] = QJsonObject();
    QString error;
    QVERIFY(!VehicleProfile::parse(json, VehicleKind::AutomaticCar, &error));
    json = honda();
    auto markers = json.value(QStringLiteral("markers")).toObject();
    auto marker = markers.value(QStringLiteral("ecm")).toObject();
    marker[QStringLiteral("value")] = QJsonArray{0, 0, 21};
    markers[QStringLiteral("ecm")] = marker;
    json[QStringLiteral("markers")] = markers;
    QVERIFY(!VehicleProfile::parse(json, VehicleKind::AutomaticCar, &error));
}

QTEST_GUILESS_MAIN(tst_VehicleData)
#include "tst_vehicle_data.moc"
