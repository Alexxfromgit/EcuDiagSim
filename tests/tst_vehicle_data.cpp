#include "TestUtil.h"
#include "AddonTestUtil.h"
#include "addons/AddonRegistry.h"
#include "vehicle/VehicleProfile.h"
#include "sim/ScenarioRunner.h"
#include "diag/DtcCatalog.h"
#include "ecu/Ecus.h"

#include <QJsonDocument>
#include <QTemporaryDir>

#include <cmath>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <utility>

using namespace ecusim;

namespace {
QJsonObject fixture()
{
    QFile file(QStringLiteral(ECUSIM_SOURCE_DIR "/tests/fixtures/profile-car/profile.json"));
    if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot read the profile fixture");
    return QJsonDocument::fromJson(file.readAll()).object();
}

/// A numeric parameter of the fixture.
double parameter(const char *name)
{
    const auto value = fixture().value(QStringLiteral("parameters")).toObject().value(QLatin1String(name))
                           .toObject().value(QStringLiteral("value"));
    if (!value.isDouble()) qFatal("The profile fixture has no number %s", name);
    return value.toDouble();
}

/// The rolling circumference of the fixture's tyres, as the ABS coding stores it.
int circumferenceMm() { return static_cast<int>(std::lround(2.0 * std::numbers::pi * parameter("wheelRadiusM") * 1000.0)); }

/// The fixture profile with some parameters overridden (evidence borrowed from tankL).
QJsonObject fixtureWith(std::initializer_list<std::pair<const char *, double>> values)
{
    auto json = fixture();
    auto parameters = json.value(QStringLiteral("parameters")).toObject();
    const auto evidence = parameters.value(QStringLiteral("tankL")).toObject();
    for (const auto &[name, value] : values) {
        auto record = evidence;
        record[QStringLiteral("value")] = value;
        parameters[QLatin1String(name)] = record;
    }
    json[QStringLiteral("parameters")] = parameters;
    return json;
}

/// The same profile without its circuit (version 1): the generic, engine-sized sensors apply.
QJsonObject withoutCircuit(QJsonObject json)
{
    json.remove(QStringLiteral("electrical"));
    json[QStringLiteral("profileVersion")] = 1;
    return json;
}

std::shared_ptr<const VehicleProfile> parsed(const QJsonObject &json)
{
    QString error;
    auto profile = VehicleProfile::parse(json, VehicleKind::AutomaticCar, &error);
    if (!profile)
        qWarning("%s", qPrintable(error));
    return profile;
}
}

class tst_VehicleData : public QObject
{
    Q_OBJECT
private slots:
    void profileDrivesPlantAndSensors();
    void automaticStopsAtFifth();
    void reverseFollowsTheProfile();
    void fullTankSurvivesBusAndObd();
    void evidenceStatuses();
    void invalidProfiles_data();
    void invalidProfiles();
    void registryRequiresSchemaTwo();
    void textAndIdentifiersMatchThePackager();
    void fastEngineFitsCanAndObd();
    void largeEngineMafStaysHealthy();
    void absCodingFollowsTheWheels();
    void speedAndFuelStayWithinTheBus();
    void absCodingLessonUsesTheFittedTyres();
    void profileBaselineLesson();
};

void tst_VehicleData::profileDrivesPlantAndSensors()
{
    QString error;
    const auto profile = VehicleProfile::parse(fixture(), VehicleKind::AutomaticCar, &error);
    QVERIFY2(profile, qPrintable(error));
    VehicleConfig config;
    config.setProfile(profile);
    const auto withEquipment = config.united(VehicleConfig::fromIds({QStringLiteral("srs")}));
    QVERIFY(withEquipment.profile() == profile);
    QVERIFY(withEquipment.has(Equipment::Srs));
    Simulation sim(withEquipment);
    const double tank = parameter("tankL");
    QCOMPARE(sim.vehicle().params().displacementL, parameter("displacementL"));
    QCOMPARE(sim.vehicle().tankLitres(), tank);
    QCOMPARE(sim.sensors().fls.config().physMax, tank);
    const auto ratios = fixture().value(QStringLiteral("parameters")).toObject().value(QStringLiteral("ratios"))
                            .toObject().value(QStringLiteral("value")).toArray();
    QCOMPARE(ratios.size(), 5); // one fewer than the generic car
    QCOMPARE(sim.vehicle().params().gearCount, 5);
    for (int gear = 1; gear <= 5; ++gear)
        QCOMPARE(sim.vehicle().gearRatio(gear), ratios.at(gear - 1).toDouble());
    QCOMPARE(sim.vehicle().gearRatio(6), 0.0);
    QCOMPARE(sim.vehicle().gearRatio(-1), parameter("reverseRatio"));
    sim.vehicle().setFuelLevel(tank + 35);
    QCOMPARE(sim.vehicle().fuelLevel(), tank);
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
    config.setProfile(VehicleProfile::parse(fixture(), VehicleKind::AutomaticCar, &error));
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
    config.setProfile(VehicleProfile::parse(fixture(), VehicleKind::AutomaticCar, &error));
    QVERIFY2(config.profile(), qPrintable(error));
    Simulation sim(config);
    const double tank = parameter("tankL");
    QVERIFY(tank > 63.75); // more than the 8-bit FuelLevel signal can carry
    sim.vehicle().setFuelLevel(tank);
    sim.driver().ignition = Ignition::On;
    sim.run(1500);
    QCOMPARE(sim.signal(QStringLiteral("FuelLevel")), 63.75);
    QCOMPARE(sim.signal(QStringLiteral("FuelLevelExtended")), tank);
    QCOMPARE(sim.ipc().state().fuelLevel, tank);
    QCOMPARE(testutil::ask(sim, DiagId::EcmRequest, "01 2F"), testutil::hex("41 2F FF"));
}

void tst_VehicleData::profileBaselineLesson()
{
    QString error;
    VehicleConfig config;
    config.setProfile(VehicleProfile::parse(fixture(), VehicleKind::AutomaticCar, &error));
    QVERIFY2(config.profile(), qPrintable(error));
    Simulation sim(config);
    QVERIFY2(sim.scenario().loadFile(QStringLiteral(ECUSIM_SOURCE_DIR
        "/tests/fixtures/profile-car/lessons/01-profile-baseline.json"), &error), qPrintable(error));
    sim.scenario().start();
    QVERIFY(sim.runUntil([&] { return sim.scenario().finished(); }, 30000));
    QCOMPARE(sim.scenario().state(), ScenarioRunner::State::Passed);
}

void tst_VehicleData::reverseFollowsTheProfile()
{
    VehicleConfig config;
    config.setProfile(parsed(fixtureWith({{"reverseRatio", 0}})));
    QVERIFY(config.profile());
    Simulation automatic(config);
    automatic.driver().selector = Selector::R;
    automatic.step();
    QCOMPARE(automatic.driver().selector, Selector::N);
    QCOMPARE(automatic.vehicle().engagedGear(), 0);
    QVERIFY(automatic.scenario().loadJson(R"({"steps":[{"action":"selector","value":"R"}]})"));
    automatic.scenario().start();
    QVERIFY(automatic.runUntil([&] { return automatic.scenario().finished(); }, 100));
    QCOMPARE(automatic.scenario().state(), ScenarioRunner::State::Failed);

    auto bike = fixtureWith({{"reverseRatio", 2}});
    bike.remove(QStringLiteral("electrical"));
    bike[QStringLiteral("profileVersion")] = 1;
    const auto reverse = bike.value(QStringLiteral("parameters")).toObject().value(QStringLiteral("reverseRatio"));
    bike[QStringLiteral("simulation")] = QStringLiteral("motorcycle");
    bike[QStringLiteral("parameters")] = QJsonObject{{QStringLiteral("reverseRatio"), reverse}};
    config.setKind(VehicleKind::Motorcycle);
    QString error;
    config.setProfile(VehicleProfile::parse(bike, config.kind(), &error));
    QVERIFY2(config.profile(), qPrintable(error));
    Simulation motorcycle(config);
    QVERIFY(motorcycle.scenario().loadJson(R"({"simulations":["motorcycle"],"steps":[
        {"action":"clutch","value":100},{"action":"manualGear","value":-1}]})"));
    motorcycle.scenario().start();
    QVERIFY(motorcycle.runUntil([&] { return motorcycle.scenario().finished(); }, 100));
    QCOMPARE(motorcycle.scenario().state(), ScenarioRunner::State::Passed);
    QCOMPARE(motorcycle.driver().manualGear, -1);
    QVERIFY(shiftReachable(config.parameters(), -1, 0));
    QVERIFY(!shiftReachable(config.parameters(), -1, 1));
}

// The fixture's values are invented, so none is "documented"; profiles of real vehicles use it.
void tst_VehicleData::evidenceStatuses()
{
    const auto withStatus = [](const char *status) {
        auto json = fixture();
        auto parameters = json.value(QStringLiteral("parameters")).toObject();
        auto record = parameters.value(QStringLiteral("tankL")).toObject();
        record[QStringLiteral("status")] = QLatin1String(status);
        parameters[QStringLiteral("tankL")] = record;
        json[QStringLiteral("parameters")] = parameters;
        return json;
    };
    for (const char *status : {"documented", "derived", "estimated"})
        QVERIFY2(parsed(withStatus(status)), status);
    QString error;
    QVERIFY(!VehicleProfile::parse(withStatus("invented"), VehicleKind::AutomaticCar, &error));
    QVERIFY(error.contains(QStringLiteral("tankL")));
}

void tst_VehicleData::invalidProfiles_data()
{
    QTest::addColumn<QString>("field");
    QTest::addColumn<QJsonValue>("value");
    QTest::newRow("negative tank") << QStringLiteral("tankL") << QJsonValue(-1);
    QTest::newRow("boolean displacement") << QStringLiteral("displacementL") << QJsonValue(true);
    QTest::newRow("unknown field") << QStringLiteral("firmware") << QJsonValue(1);
    QTest::newRow("too small tank for starting fuel") << QStringLiteral("tankL") << QJsonValue(20);
    QTest::newRow("redline below torque peak") << QStringLiteral("redlineRpm") << QJsonValue(parameter("peakTorqueRpm") - 100);
    QTest::newRow("seven ratios") << QStringLiteral("ratios") << QJsonValue(QJsonArray{7, 6, 5, 4, 3, 2, 1});
    QTest::newRow("non-decreasing ratios") << QStringLiteral("ratios") << QJsonValue(QJsonArray{3, 3, 1});
    QTest::newRow("zero ratio") << QStringLiteral("ratios") << QJsonValue(QJsonArray{3, 0});
    // Review findings: limits the transport, the sensors and the inherited thresholds cannot carry.
    QTest::newRow("redline beyond CAN and OBD rpm") << QStringLiteral("redlineRpm") << QJsonValue(16000);
    QTest::newRow("torque beyond CAN EngineTorque") << QStringLiteral("peakTorqueNm") << QJsonValue(1600);
    QTest::newRow("crank range below the limiter overshoot") << QStringLiteral("ckpMaxRpm") << QJsonValue(parameter("redlineRpm") + 100);
    QTest::newRow("idle at the idle-hold speed") << QStringLiteral("idleRpm") << QJsonValue(1100);
    QTest::newRow("idle above the fuel cut-off") << QStringLiteral("idleRpm") << QJsonValue(1500);
    QTest::newRow("tyres outside the ABS coding range") << QStringLiteral("wheelRadiusM") << QJsonValue(.4);
    QTest::newRow("air flow beyond the MAF range") << QStringLiteral("displacementL") << QJsonValue(10);
}

void tst_VehicleData::invalidProfiles()
{
    QFETCH(QString, field);
    QFETCH(QJsonValue, value);
    auto json = fixture();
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
    writeAddonFile(directory, QStringLiteral("profile.json"), QJsonDocument(fixture()).toJson());
    writeAddonManifest(directory, manifest);
    QVERIFY(!AddonRegistry::readAddon(directory, QVersionNumber(0, 4, 0), nullptr).valid());
    manifest[QStringLiteral("schemaVersion")] = 2;
    writeAddonManifest(directory, manifest);
    const auto addon = AddonRegistry::readAddon(directory, QVersionNumber(0, 4, 0), nullptr);
    QVERIFY2(addon.valid(), qPrintable(addon.error));
    QVERIFY(addon.vehicles.first().profile);
    // Source evidence is required, not just numerically valid overrides.
    auto json = fixture();
    json[QStringLiteral("sources")] = QJsonObject();
    QString error;
    QVERIFY(!VehicleProfile::parse(json, VehicleKind::AutomaticCar, &error));
    json = fixture();
    auto markers = json.value(QStringLiteral("markers")).toObject();
    auto marker = markers.value(QStringLiteral("ecm")).toObject();
    marker[QStringLiteral("value")] = QJsonArray{0, 0, 21};
    markers[QStringLiteral("ecm")] = marker;
    json[QStringLiteral("markers")] = markers;
    QVERIFY(!VehicleProfile::parse(json, VehicleKind::AutomaticCar, &error));
}

// Review findings: the loader counted UTF-16 units, and '$' accepted an identifier with a trailing
// newline. Both must agree with scripts/vehicle_profile.py.
void tst_VehicleData::textAndIdentifiersMatchThePackager()
{
    const auto withNote = [](const QString &note) {
        auto json = fixture();
        auto parameters = json.value(QStringLiteral("parameters")).toObject();
        auto record = parameters.value(QStringLiteral("tankL")).toObject();
        record[QStringLiteral("note")] = note;
        parameters[QStringLiteral("tankL")] = record;
        json[QStringLiteral("parameters")] = parameters;
        return json;
    };
    const QString emoji = QString::fromUtf8("\xF0\x9F\x9A\x97"); // one character, two UTF-16 units
    QVERIFY(parsed(withNote(emoji.repeated(1001)))); // 2002 UTF-16 units, 1001 characters
    QVERIFY(parsed(withNote(QString(2000, u'x'))));
    QString error;
    QVERIFY(!VehicleProfile::parse(withNote(emoji.repeated(2001)), VehicleKind::AutomaticCar, &error));
    QVERIFY(!VehicleProfile::parse(withNote(QString(2001, u'x')), VehicleKind::AutomaticCar, &error));

    auto json = fixture();
    auto markers = json.value(QStringLiteral("markers")).toObject();
    markers[QStringLiteral("ecm\n")] = markers.value(QStringLiteral("ecm"));
    json[QStringLiteral("markers")] = markers;
    QVERIFY(!VehicleProfile::parse(json, VehicleKind::AutomaticCar, &error));
    json = fixture();
    auto sources = json.value(QStringLiteral("sources")).toObject();
    sources[sources.begin().key() + QLatin1Char('\n')] = sources.begin().value();
    json[QStringLiteral("sources")] = sources;
    QVERIFY(!VehicleProfile::parse(json, VehicleKind::AutomaticCar, &error));
}

// Review finding: a 20,000 rpm redline and a 2,000 Nm peak passed validation but saturate CAN
// EngineRPM / OBD PID 0C (16,383.75 rpm) and CAN EngineTorque (1,547.5 Nm). At the new limits
// the engine, at the limiter, still reads true on the bus and over OBD.
void tst_VehicleData::fastEngineFitsCanAndObd()
{
    // The fastest engine accepted (a tall final drive keeps its top speed within the sensors).
    VehicleConfig fast;
    // Without the circuit: the fixture's own MAF characteristic ends below this engine's air flow.
    fast.setProfile(parsed(withoutCircuit(fixtureWith({{"redlineRpm", 15800}, {"ckpMaxRpm", 16000}, {"finalDrive", 10}}))));
    QVERIFY(fast.profile());
    Simulation sim(fast);
    testutil::startEngine(sim);
    sim.driver().selector = Selector::N;
    sim.driver().throttlePedal = 1.0;
    sim.run(8000);
    const double rpm = sim.vehicle().engineRpm();
    QVERIFY2(rpm > 15000, qPrintable(QString::number(rpm)));
    QVERIFY(std::abs(sim.signal(QStringLiteral("EngineRPM")) - rpm) < 5);
    const QByteArray pid = testutil::ask(sim, DiagId::EcmRequest, "01 0C");
    QCOMPARE(pid.size(), 4);
    QVERIFY(std::abs((static_cast<quint8>(pid[2]) * 256 + static_cast<quint8>(pid[3])) / 4.0 - rpm) < 50);

    // The strongest: torque and the fuel it burns read true on the bus.
    VehicleConfig strong;
    strong.setProfile(parsed(fixtureWith({{"redlineRpm", 6000}, {"peakTorqueNm", 1500}, {"peakTorqueRpm", 4000},
        {"torqueSpanRpm", 25000}})));
    QVERIFY(strong.profile());
    Simulation torque(strong);
    testutil::startEngine(torque);
    torque.driver().selector = Selector::N;
    torque.driver().throttlePedal = 1.0;
    torque.run(8000);
    QVERIFY(torque.vehicle().engineTorque() > 1300);
    QVERIFY(std::abs(torque.signal(QStringLiteral("EngineTorque")) - torque.vehicle().engineTorque()) < 1);
    const double fuel = torque.vehicle().fuelRateLph();
    QVERIFY2(fuel > 200, qPrintable(QString::number(fuel)));
    QVERIFY(fuel <= maxEngineFuelRateLph(torque.vehicle().params()));
    QVERIFY(std::abs(torque.signal(QStringLiteral("FuelRate")) - fuel) < 0.5);
}

// Review findings: a profile could gear the car beyond the 400 km/h of the wheel speed sensors,
// or burn more than the 655.35 l/h CAN FuelRate carries. Both are rejected; the speeds and fuel
// of accepted profiles stay within the plant's own bounds and read true on the bus.
void tst_VehicleData::speedAndFuelStayWithinTheBus()
{
    const auto withRatios = [](QJsonObject json, const QJsonArray &ratios) {
        auto parameters = json.value(QStringLiteral("parameters")).toObject();
        auto record = parameters.value(QStringLiteral("ratios")).toObject();
        record[QStringLiteral("value")] = ratios;
        parameters[QStringLiteral("ratios")] = record;
        json[QStringLiteral("parameters")] = parameters;
        return json;
    };
    QString error;
    // The reviewer's example: the fast engine through a 1:1 gear and a 3.2 final drive (over 600 km/h).
    QVERIFY(!VehicleProfile::parse(withRatios(fixtureWith({{"redlineRpm", 15800}, {"ckpMaxRpm", 16000},
        {"finalDrive", 3.2}}), QJsonArray{1.0}), VehicleKind::AutomaticCar, &error));
    QVERIFY(error.contains(QStringLiteral("speed")));
    // Review finding: the reverse gear counts too. The fast engine through a 10 final drive is
    // within the limit in the fixture's top gear but not through a 0.5 reverse (over 380 km/h).
    // Without the circuit, as above: the fixture's own MAF characteristic ends below this air flow.
    QVERIFY(VehicleProfile::parse(withoutCircuit(fixtureWith({{"redlineRpm", 15800}, {"ckpMaxRpm", 16000},
        {"finalDrive", 10}})), VehicleKind::AutomaticCar, &error));
    QVERIFY(!VehicleProfile::parse(withoutCircuit(fixtureWith({{"redlineRpm", 15800}, {"ckpMaxRpm", 16000},
        {"finalDrive", 10}, {"reverseRatio", 0.5}})), VehicleKind::AutomaticCar, &error));
    QVERIFY(error.contains(QStringLiteral("speed")));
    QVERIFY(!VehicleProfile::parse(withRatios(fixtureWith({{"finalDrive", 0.5},
        {"reverseRatio", std::numeric_limits<double>::denorm_min()}}), QJsonArray{15}), VehicleKind::AutomaticCar, &error));
    QVERIFY(error.contains(QStringLiteral("speed")));
    QVERIFY(VehicleProfile::parse(withoutCircuit(fixtureWith({{"redlineRpm", 15800}, {"ckpMaxRpm", 16000},
        {"finalDrive", 10}, {"reverseRatio", 0}})), VehicleKind::AutomaticCar, &error)); // 0: no reverse gear
    // 1 500 Nm at 9 000 rpm, up to 15 800 rpm: about 690 l/h at full load.
    QVERIFY(!VehicleProfile::parse(fixtureWith({{"redlineRpm", 15800}, {"ckpMaxRpm", 16000}, {"finalDrive", 10},
        {"peakTorqueNm", 1500}, {"peakTorqueRpm", 9000}, {"torqueSpanRpm", 25000}}), VehicleKind::AutomaticCar, &error));
    QVERIFY(error.contains(QStringLiteral("fuel")));
    // The generic vehicles are well within both limits.
    for (const auto kind : {VehicleKind::AutomaticCar, VehicleKind::Motorcycle}) {
        QVERIFY(maxGearedSpeedKph(VehicleParameters::of(kind)) < kMaxProfileSpeedKph);
        QVERIFY(maxEngineFuelRateLph(VehicleParameters::of(kind)) < kMaxProfileFuelLph);
    }

    VehicleConfig config;
    config.setProfile(parsed(fixture()));
    Simulation sim(config);
    QVERIFY(maxGearedSpeedKph(sim.vehicle().params()) < kMaxProfileSpeedKph);
    testutil::startEngine(sim);
    sim.driver().selector = Selector::D;
    sim.driver().throttlePedal = 1.0;
    for (int i = 0; i < 90; ++i) {
        sim.run(1000);
        QVERIFY(sim.vehicle().speedKph() <= maxGearedSpeedKph(sim.vehicle().params()));
        QVERIFY(sim.vehicle().fuelRateLph() <= maxEngineFuelRateLph(sim.vehicle().params()));
    }
    QVERIFY2(sim.vehicle().speedKph() > 150, qPrintable(QString::number(sim.vehicle().speedKph())));
    QVERIFY(std::abs(sim.signal(QStringLiteral("VehicleSpeed")) - sim.vehicle().speedKph()) < 1.0);
    QVERIFY(std::abs(sim.signal(QStringLiteral("WheelSpeed_FL")) - sim.vehicle().speedKph()) < 1.0);
}

// Review finding: lesson 14 wrote the generic sedan's coding 00 07 9C on every vehicle, which
// codes other tyres wrongly and stability control out. It writes the vehicle's own coding now.
void tst_VehicleData::absCodingLessonUsesTheFittedTyres()
{
    auto json = fixture();
    auto parameters = json.value(QStringLiteral("parameters")).toObject();
    auto record = parameters.value(QStringLiteral("wheelRadiusM")).toObject();
    record[QStringLiteral("value")] = 0.30; // 1885 mm = 0x075D; otherwise the generic sedan
    json[QStringLiteral("parameters")] = QJsonObject{{QStringLiteral("wheelRadiusM"), record}};
    for (const bool esc : {false, true}) {
        auto config = esc ? VehicleConfig::fromIds({QStringLiteral("esc")}) : VehicleConfig();
        config.setProfile(parsed(json));
        QVERIFY(config.profile());
        Simulation sim(config);
        QString error;
        QVERIFY2(sim.scenario().loadFile(QStringLiteral(":/ecusim/scenarios/14_abs_module_coding.json"), &error), qPrintable(error));
        sim.scenario().start();
        QVERIFY(sim.runUntil([&] { return sim.scenario().finished(); }, ScenarioRunner::kMaxLessonMs));
        QStringList failures;
        for (const ScenarioLogEntry &e : sim.scenario().log())
            if (e.level == ScenarioLogEntry::Level::Fail)
                failures << e.text;
        QVERIFY2(sim.scenario().state() == ScenarioRunner::State::Passed, qPrintable(failures.join(u'\n')));
        QCOMPARE(sim.abs().circumferenceMm(), 1885);
        QCOMPARE(testutil::ask(sim, DiagId::AbsRequest, "22 01 00"),
            testutil::hex(esc ? "62 01 00 01 07 5D" : "62 01 00 00 07 5D")); // ESC stays coded in
    }
}

// Review finding: the MAF kept its 200 g/s range while a large profiled engine draws more air,
// so a healthy meter read wrong and the ECM set a MAF fault.
void tst_VehicleData::largeEngineMafStaysHealthy()
{
    auto large = fixtureWith({{"displacementL", 6.0}, {"redlineRpm", 5800}});
    // The fixture wires its own meter, whose characteristic is made for a smaller engine: too short.
    QString error;
    QVERIFY(!VehicleProfile::parse(large, VehicleKind::AutomaticCar, &error));
    QVERIFY(error.contains(QStringLiteral("MAF")));
    // Without a wired meter the generic one is sized for the engine.
    auto config = VehicleConfig::fromIds({QStringLiteral("engine_obd")});
    config.setProfile(parsed(withoutCircuit(large)));
    QVERIFY(config.profile());
    Simulation sim(config);
    QVERIFY(sim.sensors().maf.config().physMax > maxEngineAirGps(sim.vehicle().params()));
    testutil::startEngine(sim);
    sim.driver().selector = Selector::N;
    sim.driver().throttlePedal = 1.0;
    sim.run(12000);
    QVERIFY2(sim.vehicle().airMassGps() > 250, qPrintable(QString::number(sim.vehicle().airMassGps())));
    QVERIFY(std::abs(sim.sensors().maf.value() - sim.vehicle().airMassGps()) < 1);
    for (const quint32 code : {dtc::P0101, dtc::P0102, dtc::P0103})
        QVERIFY(!sim.ecm().dtcs().testFailed(code));
    // The generic engines keep the original meter.
    Simulation sedan(VehicleConfig::fromIds({QStringLiteral("engine_obd")}));
    QCOMPARE(sedan.sensors().maf.config().physMax, 200.0);
}

// Review finding: the ABS kept the 1948 mm coding of the generic tyres for every profile.
void tst_VehicleData::absCodingFollowsTheWheels()
{
    VehicleConfig config;
    config.setProfile(parsed(fixture()));
    const int coding = circumferenceMm();
    QVERIFY(coding != AbsEcu::kDefaultCircumferenceMm);
    Simulation sim(config);
    QCOMPARE(sim.abs().factoryCircumferenceMm(), coding);
    QCOMPARE(sim.abs().circumferenceMm(), coding);
    testutil::startEngine(sim);
    QByteArray expected = testutil::hex("62 01 00 00");
    expected.append(static_cast<char>(coding >> 8)).append(static_cast<char>(coding & 0xFF));
    QCOMPARE(testutil::ask(sim, DiagId::AbsRequest, "22 01 00"), expected);
    testutil::driveTo(sim, 50.0);
    sim.run(500);
    QVERIFY(std::abs(sim.signal(QStringLiteral("VehicleSpeed")) - sim.vehicle().speedKph()) < 1.0);
    // A replaced module is repaired with the factory coding of these tyres.
    QVERIFY(sim.injectFault(QStringLiteral("abs"), {FaultType::Unconfigured}));
    sim.run(200);
    sim.clearFault(QStringLiteral("abs"));
    sim.run(200);
    QCOMPARE(sim.abs().circumferenceMm(), coding);
    QCOMPARE(Simulation().abs().circumferenceMm(), AbsEcu::kDefaultCircumferenceMm);
}

QTEST_GUILESS_MAIN(tst_VehicleData)
#include "tst_vehicle_data.moc"
