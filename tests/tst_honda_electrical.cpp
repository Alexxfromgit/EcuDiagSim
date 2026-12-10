#include "TestUtil.h"
#include "vehicle/VehicleProfile.h"
#include "sim/ScenarioRunner.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>

using namespace ecusim;

namespace {
VehicleConfig hondaConfig()
{
    QFile file(QStringLiteral(ECUSIM_SOURCE_DIR "/addons/honda-accord-cu2/profile.json"));
    if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot read Honda profile");
    QString error;
    auto profile = VehicleProfile::parse(QJsonDocument::fromJson(file.readAll()).object(), VehicleKind::AutomaticCar, &error);
    if (!profile) qFatal("Invalid Honda profile: %s", qPrintable(error));
    VehicleConfig config; config.setProfile(profile); return config;
}
Fault openCircuit() { return {FaultType::OpenCircuit}; }
}

class tst_HondaElectrical : public QObject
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
    void packagedLessons_data();
    void packagedLessons();
    void rejectsInvalidCircuits();
    void measurementExpectationsFailClosed();
    void supplyFaults_data();
    void supplyFaults();
};

void tst_HondaElectrical::primeAndCranking()
{
    Simulation sim(hondaConfig());
    sim.driver().ignition = Ignition::On;
    sim.run(100);
    QVERIFY(sim.electrical().supplied("ECM"));
    QVERIFY(sim.electrical().supplied("fuel_pump"));
    QVERIFY(*sim.electrical().voltage("a16") < .5);
    QVERIFY(*sim.electrical().voltage("pump_pin2", "g603") > 11);
    sim.run(2200);
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
    QVERIFY(*sim.electrical().voltage("a16") > 11);
    QVERIFY(std::abs(*sim.electrical().voltage("pump_pin2", "g603")) < .1);
    sim.requestEngineStart(); sim.run(200);
    QVERIFY(sim.vehicle().starterEngaged());
    QVERIFY(sim.electrical().supplied("fuel_pump"));
    sim.run(2000);
    QVERIFY(sim.vehicle().engineRunning());
    QVERIFY(!sim.vehicle().starterEngaged());
    QVERIFY(sim.electrical().supplied("fuel_pump"));
}

void tst_HondaElectrical::mainRelayFollowsIgnitionSupply()
{
    Simulation sim(hondaConfig());
    sim.run(20);
    const auto offVoltage = sim.electrical().voltage("main_coil_return");
    QVERIFY(offVoltage && *offVoltage > 11);
    QVERIFY(!sim.ecm().awake() && !sim.tcm().awake());
    QVERIFY(!sim.ecm().powerFault() && !sim.tcm().powerFault());
    QVERIFY(sim.injectFault("ecm", {FaultType::PowerLoss}));
    sim.run(20);
    QVERIFY(sim.ecm().powerFault());
    sim.clearFault("ecm");

    QVERIFY(sim.injectFault("el_acg_f7", openCircuit()));
    sim.driver().ignition = Ignition::On;
    sim.run(20);
    const auto onVoltage = sim.electrical().voltage("main_coil_return", "pcm_gnd");
    QVERIFY(onVoltage && std::abs(*onVoltage) < .1);
    QVERIFY(sim.ecm().awake() && sim.tcm().awake());
    QVERIFY(sim.electrical().supplied("fuel_pump"));
}

void tst_HondaElectrical::pumpUsesMeasuredCrankAfterPrime()
{
    Simulation sim(hondaConfig());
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
    const auto a16 = sim.electrical().voltage("a16");
    QVERIFY(a16 && *a16 > 11);
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
}

void tst_HondaElectrical::chassisShortCannotBypassBatteryCable()
{
    Simulation sim(hondaConfig());
    QVERIFY(sim.injectFault("el_battery_ground", openCircuit()));
    QVERIFY(sim.injectFault("el_g603", {FaultType::ShortToGround}));
    sim.requestEngineStart();
    sim.run(200);
    QVERIFY(!sim.vehicle().starterEngaged());
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
    QVERIFY(!sim.ecm().awake() && !sim.tcm().awake());
    const auto chassis = sim.electrical().voltage("body_ground");
    QVERIFY(chassis && *chassis > 11);
}

void tst_HondaElectrical::relayChatterPreservesOtherReadings()
{
    Simulation sim(hondaConfig());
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

void tst_HondaElectrical::pumpFaults_data()
{
    QTest::addColumn<QString>("target");
    for (const char *id : {"el_g603", "el_inertia_switch", "el_pump_coil", "el_fuel_pump"})
        QTest::newRow(id) << QString::fromLatin1(id);
}
void tst_HondaElectrical::pumpFaults()
{
    QFETCH(QString, target);
    Simulation sim(hondaConfig());
    QVERIFY(sim.injectFault(target, openCircuit()));
    sim.requestEngineStart(); sim.run(200);
    QVERIFY(sim.vehicle().starterEngaged());
    QVERIFY(sim.ecm().awake());
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
    if (target == QLatin1String("el_fuel_pump"))
        QVERIFY(*sim.electrical().voltage("pump_pin2", "g603") > 9); // voltage alone cannot detect an open winding
    sim.run(3300);
    QVERIFY(!sim.vehicle().engineRunning());
    sim.clearFault(target);
    sim.requestEngineStart(); sim.run(4000);
    QVERIFY(sim.vehicle().engineRunning());
}

void tst_HondaElectrical::starterFaults_data()
{
    QTest::addColumn<QString>("target");
    for (const char *id : {"el_pn_ground", "el_pn_switch", "el_starter_relay", "el_starter_coil", "el_starter_motor", "el_st_switch"})
        QTest::newRow(id) << QString::fromLatin1(id);
}
void tst_HondaElectrical::starterFaults()
{
    QFETCH(QString, target);
    Simulation sim(hondaConfig());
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

void tst_HondaElectrical::groundResistanceNeedsALoadTest()
{
    Simulation sim(hondaConfig());
    QVERIFY(sim.injectFault("el_g603", {FaultType::Resistance, 2, 0, true}));
    sim.driver().ignition = Ignition::On;
    sim.run(100);
    QVERIFY(*sim.electrical().voltage("pump_pin2") > 11); // positive lead looks healthy
    QVERIFY(*sim.electrical().voltage("g603") > 4);       // local ground is lifted under load
    QVERIFY(*sim.electrical().voltage("pump_pin2", "g603") < 9);
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
    sim.clearFault("el_g603"); sim.run(20);
    QVERIFY(*sim.electrical().voltage("g603") < .5);
    QVERIFY(sim.electrical().supplied("fuel_pump"));
}

void tst_HondaElectrical::sharedPcmGroundDisablesBothLogicalControllers()
{
    Simulation sim(hondaConfig());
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

void tst_HondaElectrical::shortBlowsFuseAndRepairNeedsReplacement()
{
    Simulation sim(hondaConfig());
    sim.driver().ignition = Ignition::On; sim.run(2300);
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
    QVERIFY(sim.injectFault("el_inertia_switch", {FaultType::ShortToGround}));
    sim.run(20);
    QVERIFY(sim.electrical().blownFuses().contains("el_pump_f9"));
    QVERIFY(!sim.ecm().awake() && !sim.tcm().awake());
    sim.clearFault("el_inertia_switch"); sim.run(20);
    QVERIFY(sim.injectFault("el_pump_f9", {FaultType::Resistance, .05, 0, true}));
    QVERIFY(sim.injectFault("el_pump_f9", openCircuit()));
    QCOMPARE(sim.activeFaults().size(), 1);
    QCOMPARE(sim.activeFaults().first().fault.type, FaultType::OpenCircuit);
    sim.run(20);
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
    QVERIFY(sim.electrical().blownFuses().contains("el_pump_f9"));
    sim.clearFault("el_pump_f9"); sim.run(20);
    QVERIFY(sim.electrical().blownFuses().isEmpty());
    QVERIFY(sim.ecm().awake() && sim.tcm().awake());
    sim.requestEngineStart(); sim.run(200);
    QVERIFY(sim.electrical().supplied("fuel_pump"));
}

void tst_HondaElectrical::floatingNodesAreNotZeroVolts()
{
    Simulation sim(hondaConfig());
    sim.driver().ignition = Ignition::On; sim.run(100);
    sim.injectFault("el_inertia_switch", openCircuit());
    sim.injectFault("el_g603", openCircuit()); sim.run(20);
    QVERIFY(!sim.electrical().voltage("pump_pin2"));
    QVERIFY(!sim.electrical().voltage("unknown_node"));
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
}

void tst_HondaElectrical::invalidFaultDoesNotReplaceTheExistingFault()
{
    Simulation sim(hondaConfig());
    QVERIFY(sim.injectFault("el_g603", openCircuit()));
    QVERIFY(!sim.injectFault("el_g603", {FaultType::Resistance, -1, 0, true}));
    QCOMPARE(sim.activeFaults().first().fault.type, FaultType::OpenCircuit);
}

void tst_HondaElectrical::packagedLessons_data()
{
    QTest::addColumn<QString>("file");
    for (const char *name : {"02-prime-and-ground-drop", "03-starting-and-pcm-ground", "04-pump-short-and-fuse"})
        QTest::newRow(name) << QString::fromLatin1(name) + QStringLiteral(".json");
}

void tst_HondaElectrical::packagedLessons()
{
    QFETCH(QString, file);
    Simulation sim(hondaConfig());
    QString error;
    QVERIFY2(sim.scenario().loadFile(QStringLiteral(ECUSIM_SOURCE_DIR "/addons/honda-accord-cu2/lessons/") + file, &error), qPrintable(error));
    sim.scenario().start();
    QVERIFY(sim.runUntil([&] { return sim.scenario().finished(); }, 30000));
    QStringList failures;
    for (const auto &entry : sim.scenario().log())
        if (entry.level == ScenarioLogEntry::Level::Fail) failures.append(entry.text);
    QVERIFY2(sim.scenario().state() == ScenarioRunner::State::Passed, qPrintable(failures.join(u'\n')));
}

void tst_HondaElectrical::rejectsInvalidCircuits()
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
        const auto json = edit(edit, hondaConfig().profile()->document, c.value("path").toArray(), 0, c.value("value")).toObject();
        QString error;
        QVERIFY2(!VehicleProfile::parse(json, VehicleKind::AutomaticCar, &error), qPrintable(c.value("name").toString()));
        QVERIFY(!error.isEmpty());
    }
    auto legacy = hondaConfig().profile()->document;
    legacy.remove("electrical"); legacy["profileVersion"] = 1;
    QVERIFY(VehicleProfile::parse(legacy, VehicleKind::AutomaticCar, nullptr));
    // Labels are limited in characters, as the packager counts them: 101 emoji are 202 UTF-16 units.
    const auto labelled = edit(edit, hondaConfig().profile()->document, QJsonArray{"electrical", "nodes", "ground"},
        0, QString::fromUtf8("\xF0\x9F\x9A\x97").repeated(101)).toObject();
    QString error;
    QVERIFY2(VehicleProfile::parse(labelled, VehicleKind::AutomaticCar, &error), qPrintable(error));
}

void tst_HondaElectrical::measurementExpectationsFailClosed()
{
    Simulation sim(hondaConfig());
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

void tst_HondaElectrical::supplyFaults_data()
{
    QTest::addColumn<QString>("target");
    QTest::addColumn<bool>("cranks");
    for (const char *id : {"el_main_100", "el_ig_main_50", "el_battery_ground", "el_g101", "el_engine_ground"})
        QTest::newRow(id) << QString::fromLatin1(id) << false;
    for (const char *id : {"el_pump_f9", "el_pcm_standby", "el_main_driver", "el_fi_main_f17", "el_main_relay",
                           "el_main_coil", "el_pcm_ground", "el_pcm_load"})
        QTest::newRow(id) << QString::fromLatin1(id) << true;
}

void tst_HondaElectrical::supplyFaults()
{
    QFETCH(QString, target);
    QFETCH(bool, cranks);
    Simulation sim(hondaConfig());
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

ECUSIM_TEST_SHARDED_MAIN(tst_HondaElectrical)
#include "tst_honda_electrical.moc"
