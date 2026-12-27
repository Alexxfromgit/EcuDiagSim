#include "TestUtil.h"
#include "vehicle/VehicleProfile.h"
#include "sim/ScenarioRunner.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>

using namespace ecusim;

namespace {
VehicleConfig profileConfig()
{
    QFile file(QStringLiteral(ECUSIM_SOURCE_DIR "/tests/fixtures/profile-car/profile.json"));
    if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot read the profile fixture");
    QString error;
    auto profile = VehicleProfile::parse(QJsonDocument::fromJson(file.readAll()).object(), VehicleKind::AutomaticCar, &error);
    if (!profile) qFatal("Invalid profile fixture: %s", qPrintable(error));
    VehicleConfig config; config.setProfile(profile); return config;
}
Fault openCircuit() { return {FaultType::OpenCircuit}; }
}

class tst_ProfileElectrical : public QObject
{
    Q_OBJECT
private slots:
    void primeAndCranking();
    void mainRelayFollowsIgnitionSupply();
    void pumpUsesMeasuredCrankAfterPrime();
    void chassisShortCannotBypassBatteryCable();
    void relayChatterPreservesOtherReadings();
    void pumpFaults_data();
    void pumpFaults();
    void starterFaults_data();
    void starterFaults();
    void groundResistanceNeedsALoadTest();
    void sharedPcmGroundDisablesBothLogicalControllers();
    void shortBlowsFuseAndRepairNeedsReplacement();
    void floatingNodesAreNotZeroVolts();
    void invalidFaultDoesNotReplaceTheExistingFault();
    void rejectsInvalidCircuits();
    void measurementExpectationsFailClosed();
    void supplyFaults_data();
    void supplyFaults();
};

void tst_ProfileElectrical::primeAndCranking()
{
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On;
    sim.run(100);
    QVERIFY(sim.electrical().supplied("ECM"));
    QVERIFY(sim.electrical().supplied("fuel_pump"));
    QVERIFY(*sim.electrical().voltage("pump_drv") < .5);
    QVERIFY(*sim.electrical().voltage("pump_pin2", "gnd_pump") > 11);
    sim.run(2200);
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
    QVERIFY(*sim.electrical().voltage("pump_drv") > 11);
    QVERIFY(std::abs(*sim.electrical().voltage("pump_pin2", "gnd_pump")) < .1);
    sim.requestEngineStart(); sim.run(200);
    QVERIFY(sim.vehicle().starterEngaged());
    QVERIFY(sim.electrical().supplied("fuel_pump"));
    sim.run(2000);
    QVERIFY(sim.vehicle().engineRunning());
    QVERIFY(!sim.vehicle().starterEngaged());
    QVERIFY(sim.electrical().supplied("fuel_pump"));
}

void tst_ProfileElectrical::mainRelayFollowsIgnitionSupply()
{
    Simulation sim(profileConfig());
    sim.run(20);
    const auto offVoltage = sim.electrical().voltage("main_coil_return");
    QVERIFY(offVoltage && *offVoltage > 11);
    QVERIFY(!sim.ecm().awake() && !sim.tcm().awake());
    QVERIFY(!sim.ecm().powerFault() && !sim.tcm().powerFault());
    QVERIFY(sim.injectFault("ecm", {FaultType::PowerLoss}));
    sim.run(20);
    QVERIFY(sim.ecm().powerFault());
    sim.clearFault("ecm");

    QVERIFY(sim.injectFault("el_charge_fuse", openCircuit()));
    sim.driver().ignition = Ignition::On;
    sim.run(20);
    const auto onVoltage = sim.electrical().voltage("main_coil_return", "pcm_gnd");
    QVERIFY(onVoltage && std::abs(*onVoltage) < .1);
    QVERIFY(sim.ecm().awake() && sim.tcm().awake());
    QVERIFY(sim.electrical().supplied("fuel_pump"));
}

void tst_ProfileElectrical::pumpUsesMeasuredCrankAfterPrime()
{
    Simulation sim(profileConfig());
    QVERIFY(sim.injectFault("ckp", openCircuit()));
    sim.driver().ignition = Ignition::On;
    sim.run(100);
    QVERIFY(sim.electrical().supplied("fuel_pump"));
    sim.run(2200);
    sim.requestEngineStart();
    sim.run(200);
    QVERIFY(sim.vehicle().starterEngaged());
    QVERIFY(sim.vehicle().engineRpm() > 50);
    QCOMPARE(sim.sensors().ckp.value(), 0.0);
    const auto pump_drv = sim.electrical().voltage("pump_drv");
    QVERIFY(pump_drv && *pump_drv > 11);
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
}

void tst_ProfileElectrical::chassisShortCannotBypassBatteryCable()
{
    Simulation sim(profileConfig());
    QVERIFY(sim.injectFault("el_battery_ground", openCircuit()));
    QVERIFY(sim.injectFault("el_gnd_pump", {FaultType::ShortToGround}));
    sim.requestEngineStart();
    sim.run(200);
    QVERIFY(!sim.vehicle().starterEngaged());
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
    QVERIFY(!sim.ecm().awake() && !sim.tcm().awake());
    const auto chassis = sim.electrical().voltage("body_ground");
    QVERIFY(chassis && *chassis > 11);
}

void tst_ProfileElectrical::relayChatterPreservesOtherReadings()
{
    Simulation sim(profileConfig());
    QVERIFY(sim.injectFault("el_engine_ground", {FaultType::Resistance, .3, 0, true}));
    sim.requestEngineStart();
    sim.run(200);
    const auto battery = sim.electrical().voltage("battery");
    QVERIFY(battery && *battery > 11);
    QVERIFY(!sim.vehicle().starterEngaged());
    QVERIFY(sim.ecm().awake() && sim.tcm().awake());
    QVERIFY(sim.electrical().supplied("fuel_pump"));
    sim.clearFault("el_engine_ground");
    sim.run(200);
    QVERIFY(sim.vehicle().starterEngaged());
}

void tst_ProfileElectrical::pumpFaults_data()
{
    QTest::addColumn<QString>("target");
    for (const char *id : {"el_gnd_pump", "el_inertia_switch", "el_pump_coil", "el_fuel_pump"})
        QTest::newRow(id) << QString::fromLatin1(id);
}
void tst_ProfileElectrical::pumpFaults()
{
    QFETCH(QString, target);
    Simulation sim(profileConfig());
    QVERIFY(sim.injectFault(target, openCircuit()));
    sim.requestEngineStart(); sim.run(200);
    QVERIFY(sim.vehicle().starterEngaged());
    QVERIFY(sim.ecm().awake());
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
    if (target == QLatin1String("el_fuel_pump"))
        QVERIFY(*sim.electrical().voltage("pump_pin2", "gnd_pump") > 9); // voltage alone cannot detect an open winding
    sim.run(3300);
    QVERIFY(!sim.vehicle().engineRunning());
    sim.clearFault(target);
    sim.requestEngineStart(); sim.run(4000);
    QVERIFY(sim.vehicle().engineRunning());
}

void tst_ProfileElectrical::starterFaults_data()
{
    QTest::addColumn<QString>("target");
    for (const char *id : {"el_pn_ground", "el_pn_switch", "el_starter_relay", "el_starter_coil", "el_starter_motor", "el_st_switch"})
        QTest::newRow(id) << QString::fromLatin1(id);
}
void tst_ProfileElectrical::starterFaults()
{
    QFETCH(QString, target);
    Simulation sim(profileConfig());
    QVERIFY(sim.injectFault(target, openCircuit()));
    sim.requestEngineStart(); sim.run(200);
    QVERIFY(!sim.vehicle().starterEngaged());
    QVERIFY(sim.ecm().awake());
    sim.run(3300);
    QVERIFY(!sim.vehicle().engineRunning());
    sim.clearFault(target);
    sim.requestEngineStart(); sim.run(4000);
    QVERIFY(sim.vehicle().engineRunning());
}

void tst_ProfileElectrical::groundResistanceNeedsALoadTest()
{
    Simulation sim(profileConfig());
    QVERIFY(sim.injectFault("el_gnd_pump", {FaultType::Resistance, 2, 0, true}));
    sim.driver().ignition = Ignition::On;
    sim.run(100);
    QVERIFY(*sim.electrical().voltage("pump_pin2") > 11); // positive lead looks healthy
    QVERIFY(*sim.electrical().voltage("gnd_pump") > 4);       // local ground is lifted under load
    QVERIFY(*sim.electrical().voltage("pump_pin2", "gnd_pump") < 9);
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
    sim.clearFault("el_gnd_pump"); sim.run(20);
    QVERIFY(*sim.electrical().voltage("gnd_pump") < .5);
    QVERIFY(sim.electrical().supplied("fuel_pump"));
}

void tst_ProfileElectrical::sharedPcmGroundDisablesBothLogicalControllers()
{
    Simulation sim(profileConfig());
    testutil::startEngine(sim);
    QVERIFY(sim.tcm().awake());
    QVERIFY(sim.injectFault("el_pcm_ground", openCircuit()));
    sim.run(1500);
    QVERIFY(!sim.vehicle().engineRunning());
    QVERIFY(sim.ecm().powerFault() && sim.tcm().powerFault());
    QVERIFY(!sim.ecm().awake() && !sim.tcm().awake());
    QVERIFY(sim.bcm().awake());
    sim.clearFault("el_pcm_ground");
    sim.driver().ignition = Ignition::Off; sim.run(50);
    testutil::startEngine(sim);
    QVERIFY(sim.tcm().awake());
}

void tst_ProfileElectrical::shortBlowsFuseAndRepairNeedsReplacement()
{
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On; sim.run(2300);
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
    QVERIFY(sim.injectFault("el_inertia_switch", {FaultType::ShortToGround}));
    sim.run(20);
    QVERIFY(sim.electrical().blownFuses().contains("el_pump_fuse"));
    QVERIFY(!sim.ecm().awake() && !sim.tcm().awake());
    sim.clearFault("el_inertia_switch"); sim.run(20);
    QVERIFY(sim.injectFault("el_pump_fuse", {FaultType::Resistance, .05, 0, true}));
    QVERIFY(sim.injectFault("el_pump_fuse", openCircuit()));
    QCOMPARE(sim.activeFaults().size(), 1);
    QCOMPARE(sim.activeFaults().first().fault.type, FaultType::OpenCircuit);
    sim.run(20);
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
    QVERIFY(sim.electrical().blownFuses().contains("el_pump_fuse"));
    sim.clearFault("el_pump_fuse"); sim.run(20);
    QVERIFY(sim.electrical().blownFuses().isEmpty());
    QVERIFY(sim.ecm().awake() && sim.tcm().awake());
    sim.requestEngineStart(); sim.run(200);
    QVERIFY(sim.electrical().supplied("fuel_pump"));
}

void tst_ProfileElectrical::floatingNodesAreNotZeroVolts()
{
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On; sim.run(100);
    sim.injectFault("el_inertia_switch", openCircuit());
    sim.injectFault("el_gnd_pump", openCircuit()); sim.run(20);
    QVERIFY(!sim.electrical().voltage("pump_pin2"));
    QVERIFY(!sim.electrical().voltage("unknown_node"));
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
}

void tst_ProfileElectrical::invalidFaultDoesNotReplaceTheExistingFault()
{
    Simulation sim(profileConfig());
    QVERIFY(sim.injectFault("el_gnd_pump", openCircuit()));
    QVERIFY(!sim.injectFault("el_gnd_pump", {FaultType::Resistance, -1, 0, true}));
    QCOMPARE(sim.activeFaults().first().fault.type, FaultType::OpenCircuit);
}

void tst_ProfileElectrical::rejectsInvalidCircuits()
{
    QFile file(QStringLiteral(ECUSIM_SOURCE_DIR "/tests/electrical-conformance.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto cases = QJsonDocument::fromJson(file.readAll()).array();
    // The Python package validator consumes the same mutations.
    const auto edit = [](auto &&self, QJsonValue value, const QJsonArray &path, int depth, const QJsonValue &replacement) -> QJsonValue {
        if (depth == path.size()) return replacement;
        if (path.at(depth).isDouble()) {
            auto array = value.toArray();
            const int index = path.at(depth).toInt();
            array[index] = self(self, array.at(index), path, depth + 1, replacement);
            return array;
        }
        auto object = value.toObject();
        const QString key = path.at(depth).toString();
        object[key] = self(self, object.value(key), path, depth + 1, replacement);
        return object;
    };
    for (const auto &value : cases) {
        const auto c = value.toObject();
        const auto json = edit(edit, profileConfig().profile()->document, c.value("path").toArray(), 0, c.value("value")).toObject();
        QString error;
        QVERIFY2(!VehicleProfile::parse(json, VehicleKind::AutomaticCar, &error), qPrintable(c.value("name").toString()));
        QVERIFY(!error.isEmpty());
    }
    auto legacy = profileConfig().profile()->document;
    legacy.remove("electrical"); legacy["profileVersion"] = 1;
    QVERIFY(VehicleProfile::parse(legacy, VehicleKind::AutomaticCar, nullptr));
    // Labels are limited in characters, as the packager counts them: 101 emoji are 202 UTF-16 units.
    const auto labelled = edit(edit, profileConfig().profile()->document, QJsonArray{"electrical", "nodes", "ground"},
        0, QString::fromUtf8("\xF0\x9F\x9A\x97").repeated(101)).toObject();
    QString error;
    QVERIFY2(VehicleProfile::parse(labelled, VehicleKind::AutomaticCar, &error), qPrintable(error));
}

void tst_ProfileElectrical::measurementExpectationsFailClosed()
{
    Simulation sim(profileConfig());
    QString error;
    QVERIFY(sim.scenario().loadJson(R"({"steps":[
        {"action":"expect","voltage":"missing","value":0},
        {"action":"expect","ecuOnline":"missing","value":false},
        {"action":"expect","ecuOnline":"ECM","value":"false"}
    ]})", &error));
    sim.scenario().start(); sim.run(10);
    QCOMPARE(sim.scenario().state(), ScenarioRunner::State::Failed);
    QCOMPARE(sim.scenario().failures(), 3);
}

void tst_ProfileElectrical::supplyFaults_data()
{
    QTest::addColumn<QString>("target");
    QTest::addColumn<bool>("cranks");
    for (const char *id : {"el_main_100", "el_ig_main_50", "el_battery_ground", "el_gnd_engine", "el_engine_ground"})
        QTest::newRow(id) << QString::fromLatin1(id) << false;
    for (const char *id : {"el_pump_fuse", "el_pcm_standby", "el_main_driver", "el_efi_fuse", "el_main_relay",
                           "el_main_coil", "el_pcm_ground", "el_pcm_load"})
        QTest::newRow(id) << QString::fromLatin1(id) << true;
}

void tst_ProfileElectrical::supplyFaults()
{
    QFETCH(QString, target);
    QFETCH(bool, cranks);
    Simulation sim(profileConfig());
    QVERIFY(sim.injectFault(target, openCircuit()));
    sim.requestEngineStart(); sim.run(200);
    QVERIFY(!sim.ecm().awake() && !sim.tcm().awake());
    QVERIFY(sim.bcm().awake()); // this profile has not yet bound the body supplies
    QCOMPARE(sim.vehicle().starterEngaged(), cranks);
    sim.run(3300);
    QVERIFY(!sim.vehicle().engineRunning());
    sim.clearFault(target); sim.driver().ignition = Ignition::Off; sim.run(50);
    testutil::startEngine(sim);
    QVERIFY(sim.vehicle().engineRunning());
}

ECUSIM_TEST_SHARDED_MAIN(tst_ProfileElectrical)
#include "tst_profile_electrical.moc"
