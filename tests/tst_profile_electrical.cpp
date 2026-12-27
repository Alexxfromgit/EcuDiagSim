#include "TestUtil.h"
#include "vehicle/VehicleProfile.h"
#include "sim/ScenarioRunner.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QRegularExpression>
#include "diag/DtcCatalog.h"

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
// Expected values come from the fixture itself, so its invented numbers can change freely.
QJsonObject fixtureElectrical() { return profileConfig().profile()->document.value("electrical").toObject(); }
QJsonObject fixtureBranch(const char *id)
{
    for (const auto &value : fixtureElectrical().value("branches").toArray())
        if (value.toObject().value("id").toString() == QLatin1String(id)) return value.toObject();
    qFatal("The profile fixture has no branch %s", id);
    return {}; // unreachable; MSVC does not see that qFatal never returns
}
double number(const QJsonObject &object, const char *key)
{
    const auto value = object.value(QLatin1String(key));
    if (!value.isDouble()) qFatal("The profile fixture has no number %s", key);
    return value.toDouble();
}
double branchNumber(const char *id, const char *key) { return number(fixtureBranch(id), key); }
double parameter(const char *name)
{
    return number(profileConfig().profile()->document.value("parameters").toObject().value(QLatin1String(name)).toObject(), "value");
}
QJsonObject fixtureSensor(const char *id)
{
    const auto sensor = fixtureElectrical().value("sensors").toObject().value(QLatin1String(id)).toObject();
    if (sensor.isEmpty()) qFatal("The profile fixture has no sensor %s", id);
    return sensor;
}
/// The voltage of a sensor's characteristic at a physical value (linear between its points).
double sensorVolts(const char *id, double physical)
{
    const auto curve = fixtureSensor(id).value("curve").toArray();
    for (qsizetype i = 1; i < curve.size(); ++i) {
        const auto a = curve.at(i - 1).toArray(), b = curve.at(i).toArray();
        if (physical >= a.at(0).toDouble() && physical <= b.at(0).toDouble())
            return a.at(1).toDouble() + (b.at(1).toDouble() - a.at(1).toDouble())
                * (physical - a.at(0).toDouble()) / (b.at(0).toDouble() - a.at(0).toDouble());
    }
    qFatal("%s has no characteristic at %f", id, physical);
    return 0; // unreachable, as above
}
/// The alternator's regulated voltage; a healthy system stays within kChargingDrop of it.
double chargingSetPoint() { return branchNumber("el_alternator", "volts"); }
constexpr double kChargingDrop = 0.6;
Fault openCircuit() { return {FaultType::OpenCircuit}; }
// The fixture's own codes for monitors whose codes are manufacturer-specific (electrical.dtcs).
constexpr quint32 kEldLow = saeDtc('P', 0x1E01);
constexpr quint32 kEldHigh = saeDtc('P', 0x1E02);
constexpr quint32 kEtcsRelayOn = saeDtc('P', 0x1E11);
constexpr quint32 kEtcsRelayOff = saeDtc('P', 0x1E12);
void keepChargingInputs(QJsonObject &electrical, const QStringList &keep)
{
    auto inputs = electrical.value("signals").toObject();
    for (const auto *key : {"eld", "alt_l", "alt_f", "alt_c"})
        if (!keep.contains(key)) inputs.remove(key);
    electrical["signals"] = inputs;
}
VehicleConfig profileObdConfig() { auto config = profileConfig(); config.fit(Equipment::EngineObd); return config; }
/// Empty when the PCM-side voltage of a node is within tolerance, otherwise a description.
QString pinNear(Simulation &sim, const char *node, double expected, double tolerance = .05)
{
    const auto v = sim.electrical().voltage(QString::fromLatin1(node), QStringLiteral("pcm_gnd"));
    if (v && std::abs(*v - expected) < tolerance) return {};
    return QStringLiteral("%1 = %2 V, expected %3 V").arg(QString::fromLatin1(node)).arg(v ? *v : -1).arg(expected);
}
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
    void normallyClosedRelayChainSettles();
    void sourceFeedbackPreservesOtherReadings();
    void pumpFaults_data();
    void pumpFaults();
    void starterFaults_data();
    void starterFaults();
    void groundResistanceNeedsALoadTest();
    void sharedPcmGroundDisablesBothLogicalControllers();
    void shortBlowsFuseAndRepairNeedsReplacement();
    void mainRelayTerminalVoltages();
    void sharedEngineGround();
    void chargingCircuit_data();
    void chargingCircuit();
    void alternatorStaysOpenWithEngineStopped();
    void batterySagsWhileCrankingAndRecovers();
    void depletedBatteryStopsDischargingAndRecharges();
    void headlampsLoadTheBatteryAndAlternator();
    void lampsFollowBcmOutputs();
    void bulbFaultsAffectCurrentAndMonitoring();
    void chargingTerminalVoltages();
    void chargeLampFollowsAlternatorL();
    void openLWireHidesTheChargeLamp();
    void shortedCLineLowersTheSetPoint();
    void eldFaults_data();
    void eldFaults();
    void profileAssignsManufacturerCodes();
    void builtInCodesAreReservedFromProfiles();
    void batteryCircuitIsOptional();
    void alternatorRectifierBlocksReverseCurrent();
    void alternatorOutputIsLimited();
    void openOutputCableSettlesEveryStep();
    void chargingInputsAreWiredIndividually();
    void reinjectingKeepsABlownFuse();
    void floatingNodesAreNotZeroVolts();
    void invalidFaultDoesNotReplaceTheExistingFault();
    void sensorTerminalVoltages();
    void sensorsFollowTheirCharacteristics();
    void sensorSolveTracksSlowDrift();
    void thermistorWithHighResistancePullup();
    void sharedSensorReturn();
    void throttleSupplyShort();
    void throttleCorrelationLatchesShutdown();
    void adaptationRequiresUsableFeedback();
    void pedalTracks();
    void singlePedalTrack_data();
    void singlePedalTrack();
    void pedalCorrelation();
    void mapSensorCircuit();
    void mafSupplyAndOutput();
    void wiredSensorsOfferElementFaultsOnly();
    void genericVehicleKeepsItsSensors();
    void profileSensorThresholds();
    void lampFusesAndGrounds();
    void profileSpecifications();
    void crankSensorCircuit();
    void chatteringDriverSettles();
    void oilPressureSwitch();
    void radiatorCoolantSensor();
    void etcsTerminalVoltages();
    void etcsFaults_data();
    void etcsFaults();
    void etcsRelayStuckOn();
    void etcsShutdownSurvivesDiagnosticServices();
    void throttleActuatorBindingWithoutEtcs();
    void throttleDriveScalesResolvedEmf();
    void camSensors();
    void sharedFuseFeedsCamHeaterAndAlternator();
    void knockSensor();
    void exhaustSensorHeaters_data();
    void exhaustSensorHeaters();
    void heaterReturnShortsWhileRunning();
    void ignitionCoils();
    void ignitionCoilFaults_data();
    void ignitionCoilFaults();
    void deadCoilsWeakenAndStopTheEngine();
    void coilFaultsCountAsMisfires();
    void throttleCodesFollowTheWiring();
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
    QVERIFY(sim.injectFault("el_ckp_wire", openCircuit()));
    sim.driver().ignition = Ignition::On;
    sim.run(100);
    QVERIFY(sim.electrical().supplied("fuel_pump"));
    sim.run(2200);
    sim.requestEngineStart();
    sim.run(200);
    QVERIFY(sim.vehicle().starterEngaged());
    QVERIFY(sim.vehicle().engineRpm() > 50);
    QCOMPARE(sim.sensors().ckp.value(), 0.0);
    QVERIFY(sim.ecm().awake());
    // An open low-side driver lets the pump relay driver follow the coil feed as battery voltage sags during cranking.
    const auto coilDrop = sim.electrical().voltage("efi_main", "pump_drv");
    QVERIFY(coilDrop && std::abs(*coilDrop) < .1);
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

void tst_ProfileElectrical::normallyClosedRelayChainSettles()
{
    QJsonObject nodes{{"battery", "B"}, {"ground", "G"}};
    QJsonArray branches;
    QString previousCoil;
    for (int i = 0; i <= 7; ++i) {
        const QString node = i == 0 ? QStringLiteral("battery") : QStringLiteral("coil_feed_%1").arg(i);
        const QString coil = QStringLiteral("el_coil_%1").arg(i);
        nodes.insert(node, node);
        branches.append(QJsonObject{{"id", coil}, {"name", coil}, {"from", node}, {"to", "ground"},
                                    {"kind", "load"}, {"ohms", 100}});
        if (i > 0) {
            const QString contact = QStringLiteral("el_contact_%1").arg(i);
            branches.append(QJsonObject{{"id", contact}, {"name", contact}, {"from", "battery"}, {"to", node},
                                        {"kind", "relay"}, {"ohms", .01}, {"coil", previousCoil},
                                        {"normallyClosed", true}, {"pullInA", .07}});
        }
        previousCoil = coil;
    }
    ElectricalCircuit circuit({{"nodes", nodes}, {"branches", branches}, {"consumers", QJsonObject()}});
    circuit.step(0, 12.0, {});
    for (int i = 0; i <= 7; ++i) {
        const QString coil = QStringLiteral("el_coil_%1").arg(i);
        const double expected = i % 2 == 0 ? .12 : 0.0;
        QVERIFY2(std::abs(circuit.branchCurrent(coil) - expected) < .001, qPrintable(coil));
    }
}

void tst_ProfileElectrical::sourceFeedbackPreservesOtherReadings()
{
    // Driving the sense node to battery voltage removes the source's own pickup current.
    const QJsonArray branches{
        QJsonObject{{"id", "el_coil"}, {"from", "battery"}, {"to", "sense"}, {"kind", "load"}, {"ohms", 10}},
        QJsonObject{{"id", "el_return"}, {"from", "sense"}, {"to", "ground"}, {"kind", "load"}, {"ohms", 100}},
        QJsonObject{{"id", "el_driver"}, {"from", "sense"}, {"to", "ground"}, {"kind", "source"}, {"ohms", .01},
                    {"volts", 12}, {"control", "always"}, {"coil", "el_coil"}, {"pullInA", .05}},
    };
    ElectricalCircuit circuit({{"nodes", QJsonObject{{"battery", "B"}, {"ground", "G"}, {"sense", "Sense"}}},
                               {"branches", branches}, {"consumers", QJsonObject()}});
    circuit.step(0, 12.0, {});
    const auto sense = circuit.voltage("sense");
    QVERIFY(sense && std::abs(*sense - 12.0 * 100 / 110) < .01);
    QCOMPARE(circuit.branchCurrent("el_driver"), 0.0);
}

void tst_ProfileElectrical::pumpFaults_data()
{
    QTest::addColumn<QString>("target");
    for (const char *id : {"el_gnd_pump", "el_inertia_switch", "el_pump_coil", "el_pump_relay", "el_pump_driver", "el_fuel_pump"})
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
    sim.run(500);
    QVERIFY(sim.ecm().awake());
}

void tst_ProfileElectrical::mainRelayTerminalVoltages()
{
    // The main relay coil return is at battery voltage with the ignition OFF and about 0 V with it ON;
    // the relay output is at battery voltage when ON.
    Simulation sim(profileConfig());
    sim.run(20);
    QVERIFY(*sim.electrical().voltage("main_coil_return") > 11);
    QVERIFY(*sim.electrical().voltage("efi_fuse") > 11);
    QVERIFY(!sim.electrical().supplied("ECM"));
    sim.driver().ignition = Ignition::On; sim.run(100);
    QVERIFY(*sim.electrical().voltage("main_coil_return") < .5);
    QVERIFY(*sim.electrical().voltage("efi_main") > 11);
    QVERIFY(*sim.electrical().voltage("pump_fuse") > 11);
    // The inertia switch is upstream of relay 2 but downstream of the PCM IG1 tap.
    QVERIFY(sim.injectFault("el_inertia_switch", openCircuit()));
    sim.run(20);
    QVERIFY(*sim.electrical().voltage("pump_fuse") > 11);
    QVERIFY(sim.electrical().supplied("ECM"));
    QVERIFY(!sim.electrical().supplied("fuel_pump"));
}

void tst_ProfileElectrical::sharedEngineGround()
{
    Simulation sim(profileConfig());
    QVERIFY(sim.injectFault("el_gnd_engine", openCircuit()));
    sim.requestEngineStart(); sim.run(200);
    QVERIFY(!sim.vehicle().starterEngaged());
    QVERIFY(!sim.ecm().awake());
    QVERIFY(*sim.electrical().voltage("pcm_gnd") > 9); // floating up through PCM inputs
    sim.clearFault("el_gnd_engine");
    QVERIFY(sim.injectFault("el_pn_ground", openCircuit()));
    sim.driver().ignition = Ignition::Off; sim.run(50);
    sim.requestEngineStart(); sim.run(200);
    QVERIFY(!sim.vehicle().starterEngaged());
    QVERIFY(sim.ecm().awake()); // the P/N lead alone leaves the PCM ground intact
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

void tst_ProfileElectrical::chargingCircuit_data()
{
    QTest::addColumn<QString>("target");
    QTest::addColumn<bool>("outputAtB"); // regulated EMF still measurable at the B terminal
    QTest::newRow("charge_feed fuse") << QStringLiteral("el_charge_fuse") << false;
    QTest::newRow("ig terminal") << QStringLiteral("el_alt_ig") << false;
    QTest::newRow("b cable") << QStringLiteral("el_alt_b_cable") << true;
    QTest::newRow("alternator") << QStringLiteral("el_alternator") << false;
}

void tst_ProfileElectrical::chargingCircuit()
{
    QFETCH(QString, target);
    QFETCH(bool, outputAtB);
    Simulation sim(profileConfig());
    testutil::startEngine(sim);
    sim.run(2000);
    QVERIFY(sim.electrical().supplied("alternator"));
    // Charging check: the alternator holds its set-point with the high beams on.
    const double setPoint = chargingSetPoint(), charged = setPoint - kChargingDrop;
    sim.driver().headlamps = 2; sim.driver().highBeam = true; sim.run(2000);
    const double b = *sim.electrical().voltage("alt_b", "engine_ground");
    QVERIFY2(b > charged && b < setPoint + .05, qPrintable(QString::number(b)));
    sim.driver().headlamps = 0; sim.driver().highBeam = false; sim.run(2000);
    QVERIFY(sim.vehicle().batteryVoltage() > charged);

    QVERIFY(sim.injectFault(target, openCircuit()));
    sim.run(3000);
    QVERIFY(sim.vehicle().engineRunning()); // the engine keeps running on the battery
    QVERIFY(!sim.electrical().supplied("alternator"));
    QVERIFY(sim.vehicle().batteryVoltage() < 13.0);
    const auto atB = sim.electrical().voltage("alt_b", "engine_ground");
    QCOMPARE(atB && *atB > charged, outputAtB);

    sim.clearFault(target); sim.run(3000);
    QVERIFY(sim.electrical().supplied("alternator"));
    QVERIFY(sim.vehicle().batteryVoltage() > charged);
}

void tst_ProfileElectrical::alternatorStaysOpenWithEngineStopped()
{
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On; sim.run(100);
    QVERIFY(*sim.electrical().voltage("charge_feed") > 11); // IG terminal is fed with the key ON
    QVERIFY(!sim.electrical().supplied("alternator"));
    QVERIFY(std::abs(*sim.electrical().voltage("alt_b", "battery")) < .05); // rectifier blocks; B follows the battery
    // A generic alternator failure also stops the source while the engine runs.
    testutil::startEngine(sim);
    QVERIFY(sim.injectFault("alternator", {FaultType::Failure}));
    sim.run(100);
    QVERIFY(!sim.electrical().supplied("alternator"));
}

void tst_ProfileElectrical::batterySagsWhileCrankingAndRecovers()
{
    Simulation sim(profileConfig());
    QVERIFY(sim.battery());
    sim.driver().ignition = Ignition::On; sim.run(500);
    const double rest = sim.vehicle().batteryVoltage();
    QVERIFY2(rest > 12.2 && rest < 12.7, qPrintable(QString::number(rest)));
    sim.requestEngineStart(); sim.run(300);
    QVERIFY(sim.vehicle().starterEngaged());
    // About 170 A through the internal resistance: the terminal sags but stays crankable.
    const double cranking = sim.vehicle().batteryVoltage();
    QVERIFY2(cranking > 9.5 && cranking < 11.5, qPrintable(QString::number(cranking)));
    QVERIFY(*sim.electrical().batteryCurrentA() > 120);
    QVERIFY(sim.runUntil([&] { return sim.vehicle().engineRunning(); }, 3000));
    sim.run(8000);
    // Charging: current flows into the battery and the terminal settles near the set-point.
    QVERIFY(*sim.electrical().batteryCurrentA() < -1);
    const double charging = sim.vehicle().batteryVoltage();
    QVERIFY2(charging > chargingSetPoint() - kChargingDrop && charging < chargingSetPoint(), qPrintable(QString::number(charging)));
    QVERIFY(sim.battery()->polarizationV() > 0.3);
}

void tst_ProfileElectrical::depletedBatteryStopsDischargingAndRecharges()
{
    LeadAcidBattery battery(1, .05);
    const QJsonArray branches{
        QJsonObject{{"id", "el_lamp"}, {"kind", "load"}, {"from", "battery"}, {"to", "ground"}, {"ohms", 3.3}},
        QJsonObject{{"id", "el_charger"}, {"kind", "source"}, {"from", "battery"}, {"to", "ground"},
            {"ohms", .05}, {"volts", 14.5}, {"control", "alternator"}, {"maxA", 10}, {"rectifier", true}}};
    ElectricalCircuit circuit({{"nodes", QJsonObject{{"battery", "B"}, {"ground", "G"}}},
        {"branches", branches}, {"battery", QJsonObject{{"ohms", .01}}}});
    circuit.step(0, battery.emf(), {});
    QVERIFY(circuit.branchCurrent("el_lamp") > 3.0);
    QVERIFY(circuit.batteryCurrentA().value_or(0.0) > 3.0);
    battery.step(60.0, circuit.batteryCurrentA().value_or(0.0));
    QCOMPARE(battery.soc(), 0.0);

    circuit.step(60000, battery.emf(), {}, battery.depleted());
    QCOMPARE(circuit.branchCurrent("el_lamp"), 0.0);
    QCOMPARE(circuit.batteryCurrentA(), std::optional(0.0));
    circuit.step(61000, battery.emf(), {{"alternator", true}}, battery.depleted());
    QVERIFY(circuit.batteryCurrentA().value_or(0.0) < -1.0);
    battery.step(1.0, circuit.batteryCurrentA().value_or(0.0));
    QVERIFY(battery.soc() > 0.0);

    circuit.step(62000, battery.emf(), {}, battery.depleted());
    QVERIFY(circuit.batteryCurrentA().value_or(0.0) > 3.0);
    QVERIFY(circuit.branchCurrent("el_lamp") > 3.0);
}

void tst_ProfileElectrical::headlampsLoadTheBatteryAndAlternator()
{
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On; sim.run(3000);
    const double before = sim.vehicle().batteryVoltage(), eldBefore = *sim.vehicle().chargingSignals.eld;
    sim.driver().headlamps = 2; sim.driver().highBeam = true; sim.run(2000);
    // Two 50 W and two 65 W filaments plus 30 W of small lamps (rated at 13.2 V): about 17 A at
    // the battery's voltage, plus the PCM and ignition loads.
    QVERIFY(sim.electrical().branchCurrent("el_eld_sense") > 16);
    QVERIFY(sim.vehicle().batteryVoltage() < before - 0.15);
    QVERIFY(*sim.vehicle().chargingSignals.eld < eldBefore - 0.5); // ELD falls with load
    const double soc = sim.battery()->soc();
    sim.run(10000);
    QVERIFY(sim.battery()->soc() < soc); // the lights drain the battery with the engine stopped
    sim.driver().headlamps = 0; sim.driver().highBeam = false;
    testutil::startEngine(sim); sim.run(8000);
    const double altfLight = *sim.vehicle().chargingSignals.altF;
    const double altLight = sim.electrical().branchCurrent("el_alternator");
    sim.driver().headlamps = 2; sim.driver().highBeam = true; sim.run(3000);
    QVERIFY(sim.electrical().branchCurrent("el_alternator") > altLight + 10); // the alternator takes the load
    QVERIFY(*sim.vehicle().chargingSignals.altF < altfLight - 0.2);         // FR duty rises
    QVERIFY(sim.vehicle().batteryVoltage() > chargingSetPoint() - 1.0);
}

void tst_ProfileElectrical::lampsFollowBcmOutputs()
{
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On;
    sim.driver().highBeam = true;
    sim.run(100);
    const auto &circuit = sim.electrical();
    QVERIFY(circuit.branchCurrent("el_hl_hi_l") > 3.0);
    QVERIFY(circuit.branchCurrent("el_hl_hi_r") > 3.0);
    QVERIFY(std::abs(circuit.branchCurrent("el_hl_lo_l")) < 1e-6);

    using testutil::ask;
    using testutil::hex;
    testutil::unlockEcu(sim, DiagId::BcmRequest);
    QCOMPARE(ask(sim, DiagId::BcmRequest, "2F 40 10 03 01").left(4), hex("6F 40 10 03"));
    sim.run(25);
    QVERIFY(sim.bcm().lowLeftLampOn() && sim.bcm().lowRightLampOn());
    QVERIFY(circuit.branchCurrent("el_hl_lo_l") > 3.0);
    QVERIFY(circuit.branchCurrent("el_hl_lo_r") > 3.0);
    QVERIFY(circuit.branchCurrent("el_park_lamps") > .3);
    QVERIFY(circuit.branchCurrent("el_park_r") > .3);
    QVERIFY(circuit.branchCurrent("el_rear_lamps") > 1.0);
    QVERIFY(sim.bcm().parkingLeftLampOn() && sim.bcm().parkingRightLampOn() && sim.bcm().tailLampsOn());
    QCOMPARE(ask(sim, DiagId::BcmRequest, "2F 40 10 00").left(4), hex("6F 40 10 00"));
    sim.run(25);
    QVERIFY(std::abs(circuit.branchCurrent("el_hl_lo_l")) < 1e-6);
    // The high beams still load the ground straps. The small voltage difference
    // between the left lamp ground and the rear ground can drive a residual current through the shared lamp feed.
    for (const char *id : {"el_park_lamps", "el_park_r", "el_rear_lamps"})
        QVERIFY2(std::abs(circuit.branchCurrent(id)) < .01, id);
    QVERIFY(!sim.bcm().parkingLampsLit());

    sim.driver().headlamps = 2;
    sim.run(25);
    QVERIFY(sim.injectFault("bcm", {FaultType::PowerLoss}));
    sim.run(25);
    for (const char *id : {"el_hl_lo_l", "el_hl_lo_r", "el_hl_hi_l", "el_hl_hi_r", "el_park_lamps", "el_park_r", "el_rear_lamps"})
        QVERIFY(std::abs(circuit.branchCurrent(id)) < 1e-6);
    QVERIFY(!sim.bcm().highLeftLampOn() && !sim.bcm().parkingLampsLit());
    sim.clearFault("bcm");
    sim.run(25);
    QVERIFY(circuit.branchCurrent("el_hl_lo_l") > 3.0);
    QVERIFY(circuit.branchCurrent("el_hl_hi_l") > 3.0);
}

void tst_ProfileElectrical::bulbFaultsAffectCurrentAndMonitoring()
{
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On;
    sim.driver().headlamps = 2;
    sim.run(500);
    const auto &circuit = sim.electrical();
    const auto &bcm = sim.bcm();
    QVERIFY(bcm.lowLeftLampOn());
    QVERIFY(!bcm.dtcs().testFailed(dtc::B1601));

    QVERIFY(sim.injectFault("el_hl_lo_l", openCircuit()));
    sim.run(600);
    QCOMPARE(circuit.branchCurrent("el_hl_lo_l"), 0.0);
    QVERIFY(!bcm.lowLeftLampOn() && bcm.lowRightLampOn());
    QVERIFY(bcm.dtcs().testFailed(dtc::B1601));
    QVERIFY(sim.injectFault("bulb_low_left", {FaultType::Failure}));
    sim.clearFault("el_hl_lo_l");
    sim.run(600);
    QCOMPARE(circuit.branchCurrent("el_hl_lo_l"), 0.0);
    QVERIFY(!bcm.lowLeftLampOn() && bcm.lowRightLampOn());
    QVERIFY(bcm.dtcs().testFailed(dtc::B1601));
    sim.clearFault("bulb_low_left");
    sim.run(600);
    QVERIFY(circuit.branchCurrent("el_hl_lo_l") > 3.0);
    QVERIFY(bcm.lowLeftLampOn());
    QVERIFY(!bcm.dtcs().testFailed(dtc::B1601));

    QVERIFY(sim.injectFault("el_hl_lo_l", openCircuit()));
    QVERIFY(sim.injectFault("bulb_low_left", {FaultType::Failure}));
    sim.clearFault("bulb_low_left");
    sim.run(25);
    QCOMPARE(circuit.branchCurrent("el_hl_lo_l"), 0.0);
    QVERIFY(bcm.lowLeftBulbOpen());
}

void tst_ProfileElectrical::chargingTerminalVoltages()
{
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On; sim.run(3000);
    const auto &pcm = sim.vehicle().chargingSignals;
    QVERIFY(pcm.eldWired && pcm.altLWired && pcm.altFWired && pcm.altCWired);
    // Sensor supply about 5.0 V; L about 0 V with ignition ON; load detector within its range.
    const auto detector = fixtureBranch("el_eld_output").value("track").toObject();
    const auto field = fixtureBranch("el_alt_f_term").value("track").toObject();
    QVERIFY(std::abs(*sim.electrical().voltage("pcm_5v", "pcm_gnd") - 5.0) < .1);
    QVERIFY(*pcm.altL < .5);
    QVERIFY(*pcm.eld > number(detector, "atFullV") && *pcm.eld < number(detector, "atZeroV"));
    testutil::startEngine(sim); sim.run(5000);
    // Running: L at battery voltage, C at its drive voltage, the field monitor within its range.
    QVERIFY(std::abs(*pcm.altL - sim.vehicle().batteryVoltage()) < 1.0);
    QVERIFY2(std::abs(*pcm.altC - branchNumber("el_altc_drive", "volts")) < .3, qPrintable(QString::number(*pcm.altC)));
    QVERIFY(*pcm.altF > number(field, "atFullV") && *pcm.altF < number(field, "atZeroV"));
    QVERIFY(!sim.ecm().dtcs().testFailed(kEldLow) && !sim.ecm().dtcs().testFailed(kEldHigh));
}

void tst_ProfileElectrical::chargeLampFollowsAlternatorL()
{
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On; sim.run(4000); // past the cluster bulb check
    QVERIFY(sim.ipc().state().battery);                   // L low: not generating
    testutil::startEngine(sim); sim.run(2000);
    QVERIFY(!sim.ipc().state().battery);
    QVERIFY(sim.injectFault("el_charge_fuse", openCircuit())); sim.run(1000);
    QVERIFY(sim.ipc().state().battery); // immediately, long before the voltage falls
    QVERIFY(sim.vehicle().engineRunning());
}

void tst_ProfileElectrical::openLWireHidesTheChargeLamp()
{
    Simulation sim(profileConfig());
    QVERIFY(sim.injectFault("el_altl_wire", openCircuit()));
    sim.driver().ignition = Ignition::On; sim.run(4000);
    QVERIFY(!sim.ipc().state().battery); // the PCM reads its pull-up: no lamp with the engine stopped
    QVERIFY(*sim.vehicle().chargingSignals.altL > 11);
    QVERIFY(*sim.electrical().voltage("alt_l", "engine_ground") < .1); // the regulator does pull low
}

void tst_ProfileElectrical::shortedCLineLowersTheSetPoint()
{
    Simulation sim(profileConfig());
    testutil::startEngine(sim); sim.run(8000);
    QVERIFY(sim.vehicle().batteryVoltage() > chargingSetPoint() - kChargingDrop);
    QVERIFY(sim.injectFault("el_altc_wire", {FaultType::ShortToGround}));
    sim.run(8000);
    QVERIFY(*sim.vehicle().chargingSignals.altC < .1);
    QVERIFY2(sim.vehicle().batteryVoltage() < 13.0, qPrintable(QString::number(sim.vehicle().batteryVoltage())));
    QVERIFY(!sim.ipc().state().battery); // still generating: L stays high
    sim.clearFault("el_altc_wire"); sim.run(8000);
    QVERIFY(sim.vehicle().batteryVoltage() > chargingSetPoint() - kChargingDrop);
    // An open C line leaves the regulator at its standard set-point.
    QVERIFY(sim.injectFault("el_altc_wire", openCircuit())); sim.run(8000);
    QVERIFY(sim.vehicle().batteryVoltage() > chargingSetPoint() - kChargingDrop);
}

void tst_ProfileElectrical::eldFaults_data()
{
    QTest::addColumn<QString>("target");
    QTest::addColumn<int>("fault");
    QTest::addColumn<quint32>("code");
    QTest::newRow("output shorted") << QStringLiteral("el_eld_wire") << int(FaultType::ShortToGround) << kEldLow;
    QTest::newRow("signal open") << QStringLiteral("el_eld_wire") << int(FaultType::OpenCircuit) << kEldHigh;
    QTest::newRow("charge_feed fuse") << QStringLiteral("el_charge_fuse") << int(FaultType::OpenCircuit) << kEldHigh;
    QTest::newRow("gnd_eld") << QStringLiteral("el_gnd_eld") << int(FaultType::OpenCircuit) << kEldHigh;
}

void tst_ProfileElectrical::eldFaults()
{
    QFETCH(QString, target);
    QFETCH(int, fault);
    QFETCH(quint32, code);
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On; sim.run(3000);
    QVERIFY(!sim.ecm().dtcs().testFailed(code));
    QVERIFY(sim.injectFault(target, {static_cast<FaultType>(fault)}));
    sim.run(5000);
    QVERIFY(sim.ecm().dtcs().testFailed(code));
    sim.clearFault(target); sim.run(5000);
    QVERIFY(!sim.ecm().dtcs().testFailed(code));
}

void tst_ProfileElectrical::profileAssignsManufacturerCodes()
{
    Simulation sim(profileConfig());
    // The engine controller reports the profile's codes, with the profile's titles.
    const auto *low = sim.ecm().dtcs().find(kEldLow);
    QVERIFY(low && sim.ecm().dtcs().find(kEldHigh));
    QCOMPARE(low->def.text, QStringLiteral("Electrical load detector circuit low voltage"));
    QCOMPARE(sim.electrical().dtcTitle(kEldLow), low->def.text);
    QVERIFY(sim.electrical().dtcTitle(dtc::P0562).isEmpty());
    // Without a profile, no load detector monitor exists, so no code is defined.
    Simulation generic{VehicleConfig()};
    QVERIFY(!generic.ecm().dtcs().find(kEldLow));
    // Codes are required for a wired signal; the loader names the missing monitor.
    auto json = profileConfig().profile()->document;
    auto electrical = json.value("electrical").toObject();
    auto dtcs = electrical.value("dtcs").toObject();
    dtcs.remove("eld_high");
    electrical["dtcs"] = dtcs;
    json["electrical"] = electrical;
    QString error;
    QVERIFY(!VehicleProfile::parse(json, VehicleKind::AutomaticCar, &error));
    QVERIFY2(error.contains(QStringLiteral("eld_high")), qPrintable(error));
}

void tst_ProfileElectrical::builtInCodesAreReservedFromProfiles()
{
    // The packager cannot read the C++ catalog: dtc-rules.json must reserve every built-in code
    // in the manufacturer-controlled range, so both validators accept the same codes.
    QFile file(QStringLiteral(ECUSIM_SOURCE_DIR "/resources/vehicle-profiles/dtc-rules.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto rules = QJsonDocument::fromJson(file.readAll()).object();
    const QRegularExpression pattern(QRegularExpression::anchoredPattern(rules.value("pattern").toString()));
    QVERIFY(pattern.isValid());
    const auto reserved = rules.value("reserved").toArray();
    for (const auto &entry : dtcCatalog()) {
        const QString code = dtcToString(entry.code, false);
        if (pattern.match(code).hasMatch())
            QVERIFY2(reserved.contains(code), qPrintable(code));
        QVERIFY(!ElectricalCircuit::validDtcCode(code));
    }
    QVERIFY(ElectricalCircuit::validDtcCode(QStringLiteral("P1E01")));
    QVERIFY(ElectricalCircuit::validDtcCode(QStringLiteral("P33FF")));
    QVERIFY(!ElectricalCircuit::validDtcCode(QStringLiteral("P3400")));
}

void tst_ProfileElectrical::batteryCircuitIsOptional()
{
    // Without a battery section the circuit keeps the plant's generic voltage as an ideal source.
    auto json = profileConfig().profile()->document;
    auto electrical = json.value("electrical").toObject();
    electrical.remove("battery");
    keepChargingInputs(electrical, {});
    json["electrical"] = electrical;
    QString error;
    auto profile = VehicleProfile::parse(json, VehicleKind::AutomaticCar, &error);
    QVERIFY2(profile, qPrintable(error));
    VehicleConfig config; config.setProfile(profile);
    Simulation sim(config);
    QVERIFY(!sim.battery());
    QVERIFY(!sim.vehicle().chargingSignals.altLWired && !sim.vehicle().chargingSignals.eldWired);
    testutil::startEngine(sim); sim.run(2000);
    // The circuit re-solves for drift once the source has moved by 1 mV.
    QVERIFY(std::abs(*sim.electrical().voltage("battery") - sim.vehicle().batteryVoltage()) < 1e-3);
}

void tst_ProfileElectrical::alternatorRectifierBlocksReverseCurrent()
{
    // A shorted C line drops the set-point below the charged battery's EMF. The rectifier must
    // block instead of the alternator sinking battery current.
    Simulation sim(profileConfig());
    testutil::startEngine(sim); sim.run(8000);
    QVERIFY(sim.electrical().branchCurrent("el_alternator") > 1);
    QVERIFY(sim.injectFault("el_altc_wire", {FaultType::ShortToGround}));
    double worst = 0;
    bool blocked = false;
    for (int i = 0; i < 400; ++i) {
        sim.run(10);
        worst = std::min(worst, sim.electrical().branchCurrent("el_alternator"));
        blocked = blocked || !sim.electrical().supplied("alternator");
    }
    QVERIFY2(worst > -0.01, qPrintable(QString::number(worst)));
    QVERIFY(blocked); // not delivering while the battery sits above the low set-point
    QVERIFY(!sim.ipc().state().battery); // the regulator is still active: no charge lamp
}

void tst_ProfileElectrical::alternatorOutputIsLimited()
{
    // Minimal circuit: a 14.5 V / 0.0114 Ohm rectified source capped at 100 A feeding an ideal
    // battery through 8 mOhm. Below 12.6 V it would deliver more than 100 A.
    const auto object = [](std::initializer_list<QPair<QString, QJsonValue>> fields) {
        QJsonObject o; for (const auto &f : fields) o.insert(f.first, f.second); return o;
    };
    QJsonArray branches;
    branches.append(object({{"id", "el_src"}, {"name", "Source"}, {"from", "out"}, {"to", "ground"}, {"kind", "source"},
        {"ohms", .0114}, {"volts", 14.5}, {"control", "always"}, {"rectifier", true}, {"maxA", 100}}));
    branches.append(object({{"id", "el_cable"}, {"name", "Cable"}, {"from", "out"}, {"to", "battery"}, {"kind", "wire"}, {"ohms", .008}}));
    ElectricalCircuit circuit(object({{"nodes", object({{"battery", "B"}, {"ground", "G"}, {"out", "O"}})},
        {"branches", branches}, {"consumers", QJsonObject()}, {"primeMs", 0}}));
    circuit.step(0, 11.0, {});
    QCOMPARE(circuit.branchCurrent("el_src"), 100.0);           // constant-current at the cap
    QVERIFY(std::abs(*circuit.voltage("out") - 11.8) < .01);     // 11 V + 100 A x 8 mOhm
    QVERIFY(circuit.setFault("el_cable", openCircuit()));
    circuit.step(1, 11.0, {});
    QVERIFY(circuit.voltage("out"));
    QVERIFY(std::abs(*circuit.voltage("out") - 14.5) < .01);
    QVERIFY(std::abs(circuit.branchCurrent("el_src")) < 1e-6);
    circuit.repair("el_cable");
    circuit.step(2, 11.0, {});
    QCOMPARE(circuit.branchCurrent("el_src"), 100.0);
    circuit.step(20, 14.2, {});
    QVERIFY(std::abs(circuit.branchCurrent("el_src") - .3 / .0194) < .01); // back to a voltage source
    circuit.step(40, 15.0, {});
    QCOMPARE(circuit.branchCurrent("el_src"), 0.0);             // rectifier blocks a higher battery
    QVERIFY(circuit.voltage("out"));                             // and the solution still settles
}

void tst_ProfileElectrical::openOutputCableSettlesEveryStep()
{
    // An idle rectified output carries ~0 A; rounding must not toggle it until the solver gives up.
    Simulation sim(profileConfig());
    testutil::startEngine(sim); sim.run(2000);
    QVERIFY(sim.injectFault("el_alt_b_cable", openCircuit()));
    for (int i = 0; i < 200; ++i) {
        sim.run(1);
        QVERIFY2(sim.electrical().supplied("ECM") && sim.vehicle().engineRunning(), qPrintable(QString::number(i)));
    }
    QVERIFY(*sim.electrical().voltage("alt_b", "engine_ground") > chargingSetPoint() - kChargingDrop);
}

void tst_ProfileElectrical::chargingInputsAreWiredIndividually()
{
    const auto variant = [](const QStringList &keep) {
        auto json = profileConfig().profile()->document;
        auto electrical = json.value("electrical").toObject();
        keepChargingInputs(electrical, keep);
        json["electrical"] = electrical;
        QString error;
        auto profile = VehicleProfile::parse(json, VehicleKind::AutomaticCar, &error);
        if (!profile) qFatal("Invalid variant: %s", qPrintable(error));
        VehicleConfig config; config.setProfile(profile); return config;
    };
    {
        // L only: the charge lamp works and no ELD code can set.
        Simulation sim(variant({"alt_l"}));
        sim.driver().ignition = Ignition::On; sim.run(6000);
        QVERIFY(sim.ipc().state().battery);
        QVERIFY(!sim.ecm().dtcs().testFailed(kEldHigh));
        QVERIFY(!sim.vehicle().chargingSignals.eldWired);
    }
    {
        // ELD only: its codes run, and the cluster keeps the generic charge-lamp logic.
        Simulation sim(variant({"eld"}));
        sim.driver().ignition = Ignition::On; sim.run(3000);
        QVERIFY(sim.injectFault("el_eld_wire", openCircuit()));
        sim.run(5000);
        QVERIFY(sim.ecm().dtcs().testFailed(kEldHigh));
        QVERIFY(!sim.vehicle().chargingSignals.altLWired);
    }
}

void tst_ProfileElectrical::reinjectingKeepsABlownFuse()
{
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On; sim.run(100);
    QVERIFY(sim.injectFault("el_inertia_switch", {FaultType::ShortToGround})); sim.run(20);
    QVERIFY(sim.electrical().blownFuses().contains("el_pump_fuse"));
    QVERIFY(sim.injectFault("el_pump_fuse", {FaultType::Resistance, .5, 0, true}));
    QVERIFY(sim.injectFault("el_pump_fuse", openCircuit()));
    sim.run(20);
    QVERIFY(sim.electrical().blownFuses().contains("el_pump_fuse"));
    sim.clearFault("el_pump_fuse"); sim.clearFault("el_inertia_switch"); sim.run(20);
    QVERIFY(sim.electrical().blownFuses().isEmpty()); // clearing still replaces the fuse
}

void tst_ProfileElectrical::sensorTerminalVoltages()
{
    // Nominal terminal voltages: ignition ON, engine stopped, pedal released then pressed.
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On; sim.run(500);
    for (const char *vcc : {"vref1", "vref3", "vref4", "vref5"}) {
        const QString error = pinNear(sim, vcc, 5.0, .1);
        QVERIFY2(error.isEmpty(), qPrintable(error));
    }
    for (const auto &[node, volts] : std::initializer_list<std::pair<const char *, double>>{
             {"tpsa_pcm", sensorVolts("tps", 0)}, {"tpsb_pcm", sensorVolts("tps_b", 0)},
             {"appa_pcm", sensorVolts("app_a", 0)}, {"appb_pcm", sensorVolts("app_b", 0)},
             {"map_pcm", sensorVolts("map", VehicleModel::kBarometricKpa)},
             {"ect_pcm", sensorVolts("ect", 20)}, {"iat_pcm", sensorVolts("iat", 20)}}) {
        const QString error = pinNear(sim, node, volts, .06);
        QVERIFY2(error.isEmpty(), qPrintable(error));
    }
    sim.driver().throttlePedal = 1.0; sim.run(600); // the throttle follows the pedal at key-on
    for (const auto &[node, volts] : std::initializer_list<std::pair<const char *, double>>{
             {"appa_pcm", sensorVolts("app_a", 100)}, {"appb_pcm", sensorVolts("app_b", 100)},
             {"tpsa_pcm", sensorVolts("tps", 100)}, {"tpsb_pcm", sensorVolts("tps_b", 100)}}) {
        const QString error = pinNear(sim, node, volts);
        QVERIFY2(error.isEmpty(), qPrintable(error));
    }
    QVERIFY(!sim.ecm().limp());
    // Losing the PCM supply (the pump fuse feeds its ignition input) drops every reference output.
    QVERIFY(sim.injectFault("el_pump_fuse", openCircuit())); sim.run(50);
    QVERIFY(*sim.electrical().voltage("vref3", "pcm_gnd") < .1);
}

void tst_ProfileElectrical::sensorsFollowTheirCharacteristics()
{
    // With healthy wiring every wired sensor delivers its characteristic voltage to the PCM.
    Simulation sim(profileConfig());
    testutil::startEngine(sim);
    sim.driver().throttlePedal = .3; sim.run(3000);
    QVERIFY(!sim.ecm().hasObdPack());
    QVERIFY(!sim.ecm().dtcs().find(dtc::P0102));
    QVERIFY(!sim.sensors().o2.config().fitted);
    QCOMPARE(sim.electrical().sensorIds().size(), 13);
    for (const QString &id : sim.electrical().sensorIds()) {
        Sensor *s = sim.sensors().circuitSensor(id);
        QVERIFY2(s && s->config().wired, qPrintable(id));
        if (s->config().digital) continue; // a pulse train's average shifts with the PCM pull-up
        QVERIFY2(std::abs(s->voltage() - s->nominalVoltage()) < .03,
            qPrintable(QStringLiteral("%1: %2 V at the PCM, %3 V nominal").arg(id).arg(s->voltage()).arg(s->nominalVoltage())));
    }
    // Idle values: about 30 kPa and the air flow of a closed throttle at idle speed.
    const auto parameters = profileConfig().parameters();
    const double idleAir = engineAirGps(parameters, parameters.idleRpm, 0);
    QVERIFY(sim.ecm().engineRunning());
    sim.driver().throttlePedal = 0; sim.run(2000);
    QString error = pinNear(sim, "map_pcm", sensorVolts("map", 30), .06);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    error = pinNear(sim, "maf_vg_pcm", sensorVolts("maf", idleAir), .1);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(std::abs(sim.ecm().manifoldPressureUsed() - 30.0) < 3.0);
    QVERIFY(sim.ecm().dtcs().matching(DtcStatus::TestFailed).isEmpty());
}

void tst_ProfileElectrical::sensorSolveTracksSlowDrift()
{
    ElectricalCircuit circuit(profileConfig().profile()->document.value("electrical").toObject());
    const QHash<QString, bool> controls{{"ignition", true}};
    circuit.setSensorTargets({{"maf", 1.5}});
    circuit.step(0, 12.6, controls);
    const auto initial = circuit.sensorSignal("maf");
    QVERIFY(initial);
    for (int i = 1; i <= 500; ++i) {
        circuit.setSensorTargets({{"maf", 1.5 + .00005 * i}});
        circuit.step(i * 10, 12.6, controls);
    }
    const auto updated = circuit.sensorSignal("maf");
    QVERIFY(updated);
    QVERIFY(std::abs((*updated - *initial) - .025) < .001);
}

void tst_ProfileElectrical::thermistorWithHighResistancePullup()
{
    auto definition = profileConfig().profile()->document.value("electrical").toObject();
    auto branches = definition.value("branches").toArray();
    for (qsizetype i = 0; i < branches.size(); ++i) {
        auto branch = branches.at(i).toObject();
        if (branch.value("id") == QLatin1String("el_ect_pullup")) {
            branch["ohms"] = 1e6;
            branches[i] = branch;
            break;
        }
    }
    definition["branches"] = branches;
    ElectricalCircuit circuit(definition);
    circuit.setSensorTargets({{"ect", 4.0}});
    circuit.step(0, 12.6, {{"ignition", true}});
    const auto voltage = circuit.sensorSignal("ect");
    QVERIFY(voltage);
    QVERIFY(std::abs(*voltage - 4.0) < .03);
}

void tst_ProfileElectrical::sharedSensorReturn()
{
    // One sensor return serves ECT1 and IAT together: an open return reads both as cold (high).
    Simulation sim(profileConfig());
    testutil::startEngine(sim); sim.run(3000);
    QVERIFY(sim.injectFault("el_sret2_wire", openCircuit()));
    sim.run(3000);
    QVERIFY(sim.sensors().ect.voltage() > 4.92);
    QVERIFY(sim.sensors().iat.voltage() > 4.92);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0118));
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0113));
    QCOMPARE(sim.ecm().coolantUsed(), 80.0);  // substitute values keep the engine driveable
    QCOMPARE(sim.ecm().intakeAirUsed(), 20.0);
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0108)); // the MAP sensor has a separate return
    QVERIFY(sim.vehicle().engineRunning());
    // A short on the ECT1 signal instead reads hot (low voltage) and leaves the IAT alone.
    sim.clearFault("el_sret2_wire");
    QVERIFY(sim.injectFault("el_ect_wire", {FaultType::ShortToGround}));
    sim.run(3000);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0117));
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0113));
    sim.clearFault("el_ect_wire"); sim.run(3000);
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0117));
    QVERIFY(std::abs(sim.ecm().coolantUsed() - sim.vehicle().coolantTemp()) < 2.0);
}

void tst_ProfileElectrical::throttleSupplyShort()
{
    // The third reference feeds only the throttle body: a short loses both TP tracks, the throttle
    // control switches off and the engine keeps idling on the closed plate. The MAP reference is unaffected.
    Simulation sim(profileConfig());
    testutil::startEngine(sim); sim.run(2000);
    QVERIFY(sim.injectFault("el_vref3_wire", {FaultType::ShortToGround}));
    sim.driver().throttlePedal = .5; sim.run(2000);
    QVERIFY(*sim.electrical().voltage("vref3", "pcm_gnd") < .1);
    QVERIFY(sim.electrical().branchCurrent("el_vref3") <= branchNumber("el_vref3", "maxA") + 1e-9); // current-limited output
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0122));
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0222));
    QVERIFY(sim.ecm().throttleControlOff());
    QCOMPARE(sim.vehicle().throttleCmd, 0.0);
    QVERIFY(sim.vehicle().engineRunning());
    QVERIFY(pinNear(sim, "vref1", 5.0, .1).isEmpty());
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0107));
    // One track lost (open TP B signal): limp mode on track A, at most 25 % opening.
    sim.clearFault("el_vref3_wire"); sim.run(100);
    QVERIFY(sim.injectFault("el_tpsb_wire", openCircuit()));
    sim.driver().throttlePedal = 1.0; sim.run(2000);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0222));
    QVERIFY(!sim.ecm().throttleControlOff());
    QVERIFY(sim.ecm().limp());
    QVERIFY(std::abs(sim.vehicle().throttleCmd - .25) < 1e-9);
}

void tst_ProfileElectrical::throttleCorrelationLatchesShutdown()
{
    Simulation sim(profileConfig());
    testutil::startEngine(sim);
    sim.driver().throttlePedal = .6;
    sim.run(500);
    QVERIFY(sim.vehicle().throttleCmd > .5);
    QVERIFY(sim.injectFault("el_tpsb_wire", {FaultType::Resistance, 300000, 0, true}));
    QVERIFY(sim.runUntil([&] { return sim.ecm().throttleControlOff(); }, 1500));
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P2135));
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0222));
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0223));
    QVERIFY(sim.ecm().limp());
    QVERIFY(!sim.runUntil([&] { return sim.vehicle().throttleCmd > 0.0; }, 2500));
    QCOMPARE(sim.signal("EngineLimp"), 1.0);
    const auto status = testutil::ask(sim, DiagId::EcmRequest, "22 10 03");
    QCOMPARE(status.left(3), testutil::hex("62 10 03"));
    QCOMPARE(status.size(), 4);
    QVERIFY(status.at(3) & 0x02);
    sim.clearFault("el_tpsb_wire");
    QVERIFY(!sim.runUntil([&] { return sim.vehicle().throttleCmd > 0.0; }, 1000));
    testutil::ignitionCycle(sim);
    QVERIFY(!sim.ecm().throttleControlOff());
    QVERIFY(sim.vehicle().throttleCmd > .5);
}

void tst_ProfileElectrical::adaptationRequiresUsableFeedback()
{
    constexpr auto ecm = DiagId::EcmRequest;
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On;
    sim.run(600);
    QCOMPARE(testutil::ask(sim, ecm, "10 03").left(2), testutil::hex("50 03"));
    QVERIFY(sim.injectFault("el_vref3_wire", {FaultType::ShortToGround}));
    sim.run(500);
    QCOMPARE(testutil::ask(sim, ecm, "31 01 02 01"), testutil::hex("7F 31 22"));
    QCOMPARE(sim.vehicle().throttleCmd, 0.0);
    sim.clearFault("el_vref3_wire");
    sim.run(500);

    QCOMPARE(testutil::ask(sim, ecm, "31 01 02 01").left(5), testutil::hex("71 01 02 01 01"));
    sim.run(150);
    QVERIFY(sim.vehicle().throttleCmd > 0.1);
    QVERIFY(sim.injectFault("el_vref3_wire", {FaultType::ShortToGround}));
    sim.run(50);
    QVERIFY(!sim.ecm().adaptationRunning());
    QCOMPARE(sim.vehicle().throttleCmd, 0.0);
    sim.clearFault("el_vref3_wire");
    sim.run(500);

    QCOMPARE(testutil::ask(sim, ecm, "31 01 02 01").left(5), testutil::hex("71 01 02 01 01"));
    sim.run(150);
    QVERIFY(sim.ecm().adaptationRunning());
    QVERIFY(sim.injectFault("el_appa_wire", openCircuit()));
    QVERIFY(sim.injectFault("el_appb_wire", openCircuit()));
    sim.run(50);
    QVERIFY(!sim.ecm().adaptationRunning());
    QCOMPARE(sim.vehicle().throttleCmd, 0.0);
    QCOMPARE(testutil::ask(sim, ecm, "31 03 02 01").left(5), testutil::hex("71 03 02 01 03"));
    sim.clearFault("el_appa_wire");
    sim.clearFault("el_appb_wire");
    sim.run(500);

    const Fault stuckReleased{FaultType::Stuck, 0, 0, true};
    QVERIFY(sim.injectFault("app_a", stuckReleased));
    QVERIFY(sim.injectFault("app_b", stuckReleased));
    QCOMPARE(testutil::ask(sim, ecm, "31 01 02 01").left(5), testutil::hex("71 01 02 01 01"));
    sim.driver().throttlePedal = .5;
    sim.run(100);
    QVERIFY(sim.ecm().pedalUsed() < .01);
    QCOMPARE(testutil::ask(sim, ecm, "31 03 02 01").left(5), testutil::hex("71 03 02 01 03"));
    QCOMPARE(sim.vehicle().throttleCmd, 0.0);
}

void tst_ProfileElectrical::pedalTracks()
{
    Simulation sim(profileConfig());
    testutil::startEngine(sim); sim.run(2000);
    sim.driver().throttlePedal = 1.0; sim.run(500);
    QVERIFY(sim.vehicle().throttleCmd > .99);
    // An open A signal reads the PCM pull-down (P2122); track B keeps the car driveable in limp.
    QVERIFY(sim.injectFault("el_appa_wire", openCircuit()));
    sim.run(1500);
    QVERIFY(*sim.electrical().voltage("appa_pcm", "pcm_gnd") < .08);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P2122));
    QVERIFY(sim.ecm().limp());
    QVERIFY(std::abs(sim.vehicle().throttleCmd - .25) < 1e-9);
    QVERIFY(sim.ecm().pedalUsed() > .95); // track B still reads the full pedal
    // Both tracks lost: the request is ignored and the engine returns to idle.
    QVERIFY(sim.injectFault("el_sret5_wire", openCircuit()));
    sim.run(1500);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P2128)); // an open return floats to its reference
    QCOMPARE(sim.ecm().pedalUsed(), 0.0);
    QCOMPARE(sim.vehicle().throttleCmd, 0.0);
    QVERIFY(sim.vehicle().engineRunning());
    sim.clearFault("el_appa_wire"); sim.clearFault("el_sret5_wire"); sim.run(1500);
    QVERIFY(!sim.ecm().limp());
    QVERIFY(sim.vehicle().throttleCmd > .99);
}

void tst_ProfileElectrical::singlePedalTrack_data()
{
    QTest::addColumn<QString>("omitted");
    QTest::newRow("only A") << QStringLiteral("app_b");
    QTest::newRow("only B") << QStringLiteral("app_a");
}

void tst_ProfileElectrical::singlePedalTrack()
{
    QFETCH(QString, omitted);
    auto profile = profileConfig().profile()->document;
    auto circuit = profile.value("electrical").toObject();
    auto sensors = circuit.value("sensors").toObject();
    sensors.remove(omitted);
    circuit["sensors"] = sensors;
    QJsonArray branches;
    for (const auto &value : circuit.value("branches").toArray()) {
        if (value.toObject().value("sensor").toObject().value("id").toString() != omitted)
            branches.append(value);
    }
    circuit["branches"] = branches;
    profile["electrical"] = circuit;
    QString error;
    const auto parsed = VehicleProfile::parse(profile, VehicleKind::AutomaticCar, &error);
    QVERIFY2(parsed, qPrintable(error));
    VehicleConfig config;
    config.setProfile(parsed);
    Simulation sim(config);
    sim.driver().ignition = Ignition::On;
    sim.driver().throttlePedal = .75;
    sim.run(1500);
    QVERIFY(!sim.ecm().limp());
    QVERIFY(sim.vehicle().throttleCmd > .74);

    const auto remaining = omitted == QLatin1String("app_b") ? "el_appa_wire" : "el_appb_wire";
    QVERIFY(sim.injectFault(QString::fromLatin1(remaining), openCircuit()));
    sim.run(500);
    QVERIFY(sim.ecm().limp());
    QCOMPARE(sim.vehicle().throttleCmd, 0.0);
}

void tst_ProfileElectrical::pedalCorrelation()
{
    // A corroded B signal connection: both tracks stay in range but disagree (P2138).
    Simulation sim(profileConfig());
    testutil::startEngine(sim);
    sim.driver().throttlePedal = .5; sim.run(2000);
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P2138));
    QVERIFY(sim.injectFault("el_appb_wire", {FaultType::Resistance, 300000, 0, true}));
    sim.run(1500);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P2138));
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P2127));
    QVERIFY(sim.ecm().limp());
    QVERIFY(sim.vehicle().throttleCmd <= .25 + 1e-9);

    // A resistive B return lifts the pin above its calibrated endpoint but stays below its high limit.
    sim.clearFault("el_appb_wire");
    sim.driver().throttlePedal = 1.0;
    sim.run(1000);
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P2138));
    QVERIFY(sim.injectFault("el_sret5_wire", {FaultType::Resistance, branchNumber("el_appb_lower", "ohms") / 2, 0, true}));
    sim.run(1500);
    QCOMPARE(sim.sensors().appB.value(), 100.0);
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P2128));
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P2138));
    QVERIFY(sim.ecm().limp());
    QCOMPARE(sim.vehicle().throttleCmd, .25);
}

void tst_ProfileElectrical::mapSensorCircuit()
{
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On; sim.run(500);
    QVERIFY(std::abs(sim.ecm().manifoldPressureUsed() - 101.3) < 2.0); // key ON: barometric
    testutil::startEngine(sim); sim.run(2000);
    // An open MAP return lets the sensor output float to its reference (P0108); the PCM substitutes.
    QVERIFY(sim.injectFault("el_sret1_wire", openCircuit()));
    sim.run(2500);
    QVERIFY(*sim.electrical().voltage("map_pcm", "pcm_gnd") > 4.92);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0108));
    QCOMPARE(sim.ecm().manifoldPressureUsed(), VehicleModel::kBarometricKpa);
    sim.clearFault("el_sret1_wire");
    // An open MAP reference wire leaves the output at the PCM pull-down (P0107).
    QVERIFY(sim.injectFault("el_vref1_wire", openCircuit()));
    sim.run(2500);
    QVERIFY(*sim.electrical().voltage("map_pcm", "pcm_gnd") < .08);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0107));
    QVERIFY(sim.vehicle().engineRunning());
}

void tst_ProfileElectrical::mafSupplyAndOutput()
{
    // The MAF is supplied from the injection main relay and returns through its own signal ground.
    Simulation sim(profileObdConfig());
    testutil::startEngine(sim); sim.run(3000);
    QVERIFY(sim.electrical().branchCurrent("el_maf_heater") > .15);
    QVERIFY(sim.ecm().dtcs().matching(DtcStatus::TestFailed).isEmpty());
    QVERIFY(sim.injectFault("el_maf_ig_wire", openCircuit()));
    sim.run(1500);
    QVERIFY(*sim.electrical().voltage("maf_vg_pcm", "pcm_gnd") < .08);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0102));
    QVERIFY(sim.vehicle().engineRunning()); // speed-density substitute
    sim.clearFault("el_maf_ig_wire");
    QVERIFY(sim.injectFault("el_maf_ground", openCircuit()));
    sim.run(1500);
    QVERIFY(sim.electrical().branchCurrent("el_maf_heater") < 1e-6);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0102));
}

void tst_ProfileElectrical::wiredSensorsOfferElementFaultsOnly()
{
    // Wiring faults belong to the circuit branches; the sensor itself can still drift or stick.
    Simulation sim(profileConfig());
    for (const char *id : {"ect", "ect2", "iat", "map", "tps", "tps_b", "app_a", "app_b"}) {
        const FaultTarget *target = sim.faultTarget(QString::fromLatin1(id));
        QVERIFY2(target, id);
        QVERIFY2(!target->faultTypes.contains(FaultType::OpenCircuit), id);
        QVERIFY2(target->faultTypes.contains(FaultType::Offset), id);
    }
    // A sensor-element fault still travels through the wiring: an ECT offset of +40 degC.
    sim.driver().ignition = Ignition::On; sim.run(500);
    const double before = sim.sensors().ect.voltage();
    QVERIFY(sim.injectFault("ect", {FaultType::Offset, 40, 0, true}));
    sim.run(500);
    QVERIFY(sim.sensors().ect.voltage() < before - .5);
    QVERIFY(std::abs(sim.sensors().ect.value() - (sim.vehicle().coolantTemp() + 40)) < 2.0);
}

void tst_ProfileElectrical::genericVehicleKeepsItsSensors()
{
    // Without a sourced circuit nothing is wired: no new sensors, codes or characteristics.
    Simulation sim{VehicleConfig()};
    QVERIFY(!sim.sensors().iat.config().fitted);
    QVERIFY(!sim.sensors().tps.config().wired);
    QVERIFY(sim.sensors().tps.config().curve.isEmpty());
    QVERIFY(!sim.ecm().dtcs().find(dtc::P0107));
    QVERIFY(!sim.ecm().dtcs().find(dtc::P2138));
    QVERIFY(!sim.faultTarget(QStringLiteral("app_a")));
}

void tst_ProfileElectrical::profileSensorThresholds()
{
    // Each input's range limits come from its profile sensor (lowV / highV).
    Simulation sim(profileObdConfig());
    const auto limits = [&](const Sensor &s) { return std::pair(s.config().lowVolts, s.config().highVolts); };
    for (const auto &[id, sensor] : std::initializer_list<std::pair<const char *, const Sensor *>>{
             {"map", &sim.sensors().map}, {"ect", &sim.sensors().ect}, {"tps_b", &sim.sensors().tpsB},
             {"app_b", &sim.sensors().appB}, {"maf", &sim.sensors().maf}}) {
        const std::pair expected(number(fixtureSensor(id), "lowV"), number(fixtureSensor(id), "highV"));
        QVERIFY2(expected != std::pair(Sensor::Config::kDefaultLowVolts, Sensor::Config::kDefaultHighVolts), id);
        QVERIFY2(limits(*sensor) == expected, id);
    }
    // The MAP scale runs through the points of its characteristic.
    const double idleVolts = sensorVolts("map", 30);
    QVERIFY(std::abs(sim.sensors().map.toVoltage(101.3) - sensorVolts("map", 101.3)) < .01);
    QVERIFY(std::abs(sim.sensors().map.toPhysical(idleVolts) - 30) < .2);
    // Pedal B's range ends far below 5 V, so its own high limit catches an open return early.
    const double pedalHigh = number(fixtureSensor("app_b"), "highV");
    QVERIFY(sensorVolts("app_b", 100) < pedalHigh && pedalHigh < 4.0);
    testutil::startEngine(sim); sim.run(1000);
    QVERIFY(sim.injectFault("el_sret5_wire", openCircuit()));
    sim.run(500);
    QVERIFY(sim.sensors().appB.voltage() >= pedalHigh);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P2128));
}

void tst_ProfileElectrical::lampFusesAndGrounds()
{
    // Each lamp has its own body controller output fuse and its side's ground.
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On; sim.driver().headlamps = 2; sim.run(200);
    for (const char *load : {"el_hl_lo_l", "el_hl_lo_r", "el_park_lamps", "el_park_r", "el_rear_lamps"})
        QVERIFY2(sim.electrical().branchCurrent(load) > .3, load);
    QVERIFY(sim.electrical().supplied("low_beam_left"));
    QVERIFY(sim.electrical().supplied("low_beam_right"));
    // An open left lamp ground kills the left headlight and left position light only.
    QVERIFY(sim.injectFault("el_gnd_lamp_l", openCircuit())); sim.run(50);
    QVERIFY(!sim.electrical().supplied("low_beam_left"));
    QVERIFY(sim.electrical().supplied("low_beam_right"));
    QVERIFY(sim.electrical().branchCurrent("el_hl_lo_l") < .01);
    QVERIFY(sim.electrical().branchCurrent("el_park_lamps") < .01);
    QVERIFY(sim.electrical().branchCurrent("el_hl_lo_r") > 3);
    QVERIFY(sim.electrical().branchCurrent("el_rear_lamps") > 1); // the rear ground returns the rear lamps
    QVERIFY(!sim.bcm().parkingLeftLampOn());
    QVERIFY(sim.bcm().parkingRightLampOn());
    QVERIFY(sim.bcm().tailLampsOn());
    sim.clearFault("el_gnd_lamp_l"); sim.run(50);
    QVERIFY(sim.injectFault("el_gnd_rear", openCircuit())); sim.run(50);
    QVERIFY(sim.bcm().parkingLeftLampOn());
    QVERIFY(sim.bcm().parkingRightLampOn());
    QVERIFY(!sim.bcm().tailLampsOn());
    sim.clearFault("el_gnd_rear"); sim.run(50);
    // A short on the left low-beam feed blows its own fuse alone; the high beam stays available.
    QVERIFY(sim.injectFault("el_hl_lo_l_drv", {FaultType::ShortToGround})); sim.run(50);
    QCOMPARE(sim.electrical().blownFuses(), QStringList{QStringLiteral("el_lamp_fuse_l1")});
    sim.driver().highBeam = true; sim.run(50);
    QVERIFY(sim.electrical().branchCurrent("el_hl_hi_l") > 3);
    QVERIFY(sim.electrical().branchCurrent("el_hl_lo_r") > 3);
}

void tst_ProfileElectrical::profileSpecifications()
{
    // Profile parameters and circuit ratings reach the simulation.
    const auto config = profileConfig();
    const auto &p = config.parameters();
    for (const auto &[name, member] : std::initializer_list<std::pair<const char *, double VehicleParameters::*>>{
             {"massKg", &VehicleParameters::massKg}, {"idleRpm", &VehicleParameters::idleRpm},
             {"redlineRpm", &VehicleParameters::redlineRpm}, {"finalDrive", &VehicleParameters::finalDrive}}) {
        QCOMPARE(p.*member, parameter(name));
        QVERIFY2(p.*member != kCarParameters.*member, name); // otherwise the default would pass too
    }
    Simulation sim(config);
    QCOMPARE(sim.electrical().batteryCapacityAh(), number(fixtureElectrical().value("battery").toObject(), "capacityAh"));
    // The alternator's source resistance and current limit agree with the rating in its evidence,
    // and the field monitor's full scale lies within that rating.
    const auto rating = fixtureBranch("el_alternator").value("evidence").toObject().value("value").toObject();
    const double ratedA = number(rating, "ratedA"), ratedV = number(rating, "ratedVolts");
    const double fieldFullScaleA = number(fixtureBranch("el_alt_f_term").value("track").toObject(), "fullScaleA");
    const double amps = (chargingSetPoint() - ratedV) / branchNumber("el_alternator", "ohms");
    QVERIFY2(std::abs(amps - ratedA) < 1 && amps >= fieldFullScaleA, qPrintable(QString::number(amps)));
    QCOMPARE(branchNumber("el_alternator", "maxA"), ratedA);
    QCOMPARE(sim.electrical().branchSnapshot("el_charge_fuse").value("ratingA").toDouble(), branchNumber("el_charge_fuse", "ratingA"));
}

void tst_ProfileElectrical::chatteringDriverSettles()
{
    // With the PCM ground open its wake input and the main relay driver feed back on each other; the
    // driver must drop out (chatter) instead of leaving the whole network without a solution.
    Simulation sim(profileConfig());
    testutil::startEngine(sim); sim.run(3000);
    QVERIFY(sim.injectFault("el_pcm_ground", openCircuit()));
    for (int i = 0; i < 1500; ++i) {
        sim.run(1);
        QVERIFY2(sim.electrical().voltage("pcm_gnd"), qPrintable(QString::number(i)));
    }
    QVERIFY(!sim.electrical().supplied("ECM"));
    QVERIFY(*sim.electrical().voltage("pcm_gnd") > 5); // inputs pull it up; the oil switch pull-up partly down
}

void tst_ProfileElectrical::crankSensorCircuit()
{
    // The CKP sensor is supplied from the injection main relay; its output reads the PCM's 5 V pull-up.
    Simulation sim(profileConfig());
    testutil::startEngine(sim); sim.run(2000);
    QVERIFY(sim.vehicle().engineRunning());
    const double average = *sim.electrical().voltage("ckp_pcm", "pcm_gnd");
    QVERIFY2(average > 2.2 && average < 2.8, qPrintable(QString::number(average)));
    // A grounded signal wire: no pulses, the engine stalls and P0335 sets.
    QVERIFY(sim.injectFault("el_ckp_wire", {FaultType::ShortToGround}));
    sim.run(3000);
    QVERIFY(!sim.vehicle().engineRunning());
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0335));
    sim.clearFault("el_ckp_wire");
    // An open supply: the starter cranks but the PCM sees only its pull-up, so there is no start.
    QVERIFY(sim.injectFault("el_ckp_ig_wire", openCircuit()));
    sim.driver().ignition = Ignition::Off; sim.run(100);
    sim.requestEngineStart(); sim.run(400);
    QVERIFY(sim.vehicle().starterEngaged());
    QVERIFY(*sim.electrical().voltage("ckp_pcm", "pcm_gnd") > 4.0);
    sim.run(3000);
    QVERIFY(!sim.vehicle().engineRunning());
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0335));
    QCOMPARE(sim.sensors().ckp.circuit(), CircuitState::Open);
}

void tst_ProfileElectrical::oilPressureSwitch()
{
    // The switch grounds its PCM input (a 12 V pull-up) when the pressure is lost.
    Simulation sim(profileConfig());
    QVERIFY(!sim.faultTarget(QStringLiteral("eop"))); // the switch replaces the generic sensor
    QVERIFY(!sim.ecm().dtcs().find(dtc::P0522));
    sim.driver().ignition = Ignition::On; sim.run(500);
    QVERIFY(*sim.electrical().voltage("opsw_pcm", "pcm_gnd") < .5);
    QVERIFY(sim.ecm().oilWarning());
    const auto read = [&](const char *request) { return testutil::ask(sim, DiagId::EcmRequest, request); };
    QCOMPARE(read("22 10 05"), testutil::hex("7F 22 31"));
    QCOMPARE(read("22 10 06"), testutil::hex("7F 22 31"));
    QCOMPARE(read("22 10 3B"), testutil::hex("62 10 3B 01"));
    testutil::startEngine(sim); sim.run(2000);
    QVERIFY(*sim.electrical().voltage("opsw_pcm", "pcm_gnd") > 11);
    QVERIFY(!sim.ecm().oilWarning());
    QCOMPARE(read("22 10 3A").left(3), testutil::hex("62 10 3A"));
    QCOMPARE(read("22 10 3B"), testutil::hex("62 10 3B 00"));
    // A failing pump closes the switch: the lamp comes on while running.
    QVERIFY(sim.injectFault("oil_pump", {FaultType::Failure}));
    sim.run(3000);
    QVERIFY(sim.ecm().oilWarning());
    sim.clearFault("oil_pump"); sim.run(3000);
    QVERIFY(!sim.ecm().oilWarning());
    // A grounded switch wire keeps the lamp on; an open one hides it even with the engine stopped.
    QVERIFY(sim.injectFault("el_opsw_wire", {FaultType::ShortToGround})); sim.run(500);
    QVERIFY(sim.ecm().oilWarning());
    sim.clearFault("el_opsw_wire");
    QVERIFY(sim.injectFault("el_opsw_wire", openCircuit()));
    sim.driver().ignition = Ignition::Off; sim.run(200);
    sim.driver().ignition = Ignition::On; sim.run(500);
    QVERIFY(!sim.ecm().oilWarning());
}

void tst_ProfileElectrical::radiatorCoolantSensor()
{
    // ECT sensor 2 at the radiator outlet, on its own return: codes P2184/P2185.
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On; sim.run(500);
    QVERIFY(sim.sensors().ect2.config().wired);
    QVERIFY(std::abs(sim.ecm().radiatorCoolantUsed() - sim.vehicle().radiatorOutletTemp()) < 2.0);
    QVERIFY(pinNear(sim, "ect2_pcm", sensorVolts("ect2", 20), .1).isEmpty()); // 20 degC
    QVERIFY(sim.injectFault("el_sret6_wire", openCircuit()));
    sim.run(2500);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P2185));
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0118)); // ECT1 has a different return
    sim.clearFault("el_sret6_wire");
    QVERIFY(sim.injectFault("el_ect2_wire", {FaultType::ShortToGround}));
    sim.run(2500);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P2184));
}

void tst_ProfileElectrical::etcsTerminalVoltages()
{
    // With the ignition ON the throttle power input is at battery voltage and the relay driver
    // about 0 V; the actuator drive reads about 0 V released and nearly its full EMF pressed, its
    // return about 0 V.
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On; sim.run(60);
    QVERIFY(*sim.electrical().voltage("etcs_power_pcm", "pcm_gnd") < 1.0); // key-on check: relay released
    sim.run(500);
    QVERIFY(sim.ecm().etcsRelayCommanded());
    QVERIFY(*sim.electrical().voltage("etcs_power_pcm", "pcm_gnd") > 11);
    QVERIFY(pinNear(sim, "etcs_drv_pcm", 0, .2).isEmpty());
    QVERIFY(*sim.electrical().voltage("etcs_motor_n_pcm", "pcm_gnd") < .5);
    QVERIFY(*sim.electrical().voltage("etcs_motor_p_pcm", "pcm_gnd") < .3);
    QVERIFY(sim.electrical().supplied("throttle_actuator"));
    const double idleFuseA = sim.electrical().branchCurrent("el_etcs_fuse");
    const double idleBatteryA = *sim.electrical().batteryCurrentA();
    const double idleC1 = *sim.electrical().voltage("etcs_power_pcm", "pcm_gnd");
    sim.driver().throttlePedal = 1.0; sim.run(500);
    const double drive = *sim.electrical().voltage("etcs_motor_n_pcm", "pcm_gnd");
    const double driveEmf = branchNumber("el_etcs_drive", "volts");
    QVERIFY2(drive > .85 * driveEmf && drive < 1.05 * driveEmf, qPrintable(QString::number(drive)));
    QVERIFY(*sim.electrical().voltage("etcs_motor_p_pcm", "pcm_gnd") < .3);
    QVERIFY(sim.vehicle().throttlePos() > .95);
    const double amps = *sim.electrical().consumerCurrentA("throttle_actuator");
    QVERIFY(std::abs(*sim.electrical().consumerCurrentA("throttle_drive") - amps) < .01);
    QVERIFY2(amps > .8 && amps < 1.5, qPrintable(QString::number(amps)));
    const double loadedFuseA = sim.electrical().branchCurrent("el_etcs_fuse");
    QVERIFY(loadedFuseA > idleFuseA + .1);
    QVERIFY(std::abs((*sim.electrical().batteryCurrentA() - idleBatteryA) - (loadedFuseA - idleFuseA)) < .04);
    QVERIFY(*sim.electrical().voltage("etcs_power_pcm", "pcm_gnd") < idleC1 - .005);
    for (quint32 code : {kEtcsRelayOn, kEtcsRelayOff, dtc::P2101, dtc::P2118})
        QVERIFY(!sim.ecm().dtcs().testFailed(code));
    QVERIFY(!sim.ecm().etcsShutDown());
    sim.driver().ignition = Ignition::Off; sim.run(500);
    QVERIFY(std::abs(sim.vehicle().throttlePos() - VehicleModel::kThrottleDefault) < .005);
}

void tst_ProfileElectrical::etcsFaults_data()
{
    QTest::addColumn<QString>("target");
    QTest::addColumn<int>("fault");
    QTest::addColumn<quint32>("code");
    QTest::addColumn<bool>("pedal"); // the fault shows only once the actuator is driven hard
    const auto open = static_cast<int>(FaultType::OpenCircuit), shorted = static_cast<int>(FaultType::ShortToGround);
    // No throttle power: its fuse, the relay, its coil feed and driver return, or the power input wire.
    for (const char *id : {"el_etcs_fuse", "el_etcs_coil", "el_etcs_relay", "el_etcs_relay_ctl_wire", "el_etcs_power_wire"})
        QTest::newRow(id) << QString::fromLatin1(id) << open << kEtcsRelayOff << false;
    // Power present but no actuator current: an open motor or actuator wire.
    for (const char *id : {"el_throttle_actuator", "el_etcs_motor_n_wire", "el_etcs_motor_p_wire"})
        QTest::newRow(id) << QString::fromLatin1(id) << open << dtc::P2101 << false;
    // P2118: a short in the actuator wiring, found while pressing the pedal to the floor.
    QTest::newRow("el_etcs_motor_n_wire short") << QStringLiteral("el_etcs_motor_n_wire") << shorted << dtc::P2118 << true;
    QTest::newRow("el_etcs_motor_p_wire short") << QStringLiteral("el_etcs_motor_p_wire") << shorted << dtc::P2118 << true;
    for (const auto *id : {"el_etcs_motor_n_wire", "el_etcs_motor_p_wire"})
        QTest::newRow(qPrintable(QString::fromLatin1(id) + " resistance"))
            << QString::fromLatin1(id) << static_cast<int>(FaultType::Resistance) << dtc::P2101 << false;
}

void tst_ProfileElectrical::etcsFaults()
{
    QFETCH(QString, target);
    QFETCH(int, fault);
    QFETCH(quint32, code);
    QFETCH(bool, pedal);
    Simulation sim(profileConfig());
    Fault injected{static_cast<FaultType>(fault)};
    if (injected.type == FaultType::Resistance) {
        injected.p1 = 1.5;
        injected.hasP1 = true;
    }
    QVERIFY(sim.injectFault(target, injected));
    sim.driver().ignition = Ignition::On; sim.run(1500);
    if (pedal) {
        QVERIFY(!sim.ecm().etcsShutDown()); // at the idle holding level the short stays below the limit
        sim.driver().throttlePedal = 1.0; sim.run(500);
        sim.driver().throttlePedal = 0.0;
    }
    QVERIFY2(sim.ecm().dtcs().testFailed(code), qPrintable(target));
    QVERIFY(sim.ecm().etcsShutDown());
    QVERIFY(!sim.ecm().etcsRelayCommanded());
    QVERIFY(!sim.electrical().supplied("throttle_actuator"));
    // The plate rests at its default position: the engine runs at a fast idle and ignores the pedal.
    testutil::startEngine(sim);
    QVERIFY(sim.vehicle().engineRunning());
    QVERIFY(std::abs(sim.vehicle().throttlePos() - VehicleModel::kThrottleDefault) < .005);
    QVERIFY(sim.ecm().limp());
    const double fastIdle = sim.vehicle().engineRpm();
    QVERIFY2(fastIdle > 1000 && fastIdle < 1400, qPrintable(QString::number(fastIdle)));
    sim.driver().throttlePedal = .8; sim.run(1000);
    QVERIFY(std::abs(sim.vehicle().engineRpm() - fastIdle) < 20);
    QVERIFY(sim.ipc().state().mil);
    // Repaired, the electronic throttle works again from the next drive cycle.
    sim.driver().throttlePedal = 0.0;
    sim.clearFault(target);
    sim.run(500);
    QVERIFY(sim.ecm().etcsShutDown()); // latched for this drive cycle
    testutil::ignitionCycle(sim); sim.run(1000);
    QVERIFY(!sim.ecm().etcsShutDown());
    QVERIFY(!sim.ecm().dtcs().testFailed(code));
    sim.driver().throttlePedal = .5; sim.run(500);
    QVERIFY(sim.vehicle().throttlePos() > .45);
}

void tst_ProfileElectrical::etcsRelayStuckOn()
{
    // A grounded relay driver wire energises the relay before the PCM does: relay stuck on.
    Simulation sim(profileConfig());
    QVERIFY(sim.injectFault("el_etcs_relay_ctl_wire", {FaultType::ShortToGround}));
    sim.driver().ignition = Ignition::On; sim.run(60);
    QVERIFY(*sim.electrical().voltage("etcs_power_pcm", "pcm_gnd") > 11);
    sim.run(500);
    QVERIFY(sim.ecm().dtcs().testFailed(kEtcsRelayOn));
    QVERIFY(!sim.ecm().etcsShutDown()); // the throttle still works; the relay just cannot be released
    QVERIFY(!sim.ecm().dtcs().testFailed(kEtcsRelayOff));
    sim.clearFault("el_etcs_relay_ctl_wire");
    testutil::ignitionCycle(sim); sim.run(500);
    QVERIFY(!sim.ecm().dtcs().testFailed(kEtcsRelayOn));
}

void tst_ProfileElectrical::etcsShutdownSurvivesDiagnosticServices()
{
    constexpr auto ecm = DiagId::EcmRequest;
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On;
    QVERIFY(sim.injectFault("el_etcs_motor_n_wire", openCircuit()));
    sim.run(1000);
    QVERIFY(sim.ecm().etcsShutDown());
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P2101));

    for (const auto &[request, response] : {std::pair{"04", "44"}, std::pair{"14 FF FF FF", "54"},
                                            std::pair{"11 01", "51 01"}}) {
        QCOMPARE(testutil::ask(sim, ecm, request), testutil::hex(response));
        sim.driver().throttlePedal = 0.5;
        for (int elapsed = 0; elapsed < 400; ++elapsed) {
            sim.step();
            QVERIFY(sim.ecm().etcsShutDown());
            QVERIFY(!sim.ecm().etcsRelayCommanded());
        }
        QVERIFY(sim.ecm().dtcs().testFailed(dtc::P2101));
        QVERIFY(sim.ecm().dtcs().milRequested());
        QVERIFY(std::abs(sim.vehicle().throttlePos() - VehicleModel::kThrottleDefault) < .005);
    }
    sim.clearFault("el_etcs_motor_n_wire");
    testutil::ignitionCycle(sim);
    sim.run(500);
    QVERIFY(!sim.ecm().etcsShutDown());
    QVERIFY(sim.vehicle().throttlePos() > .45);
}

void tst_ProfileElectrical::throttleActuatorBindingWithoutEtcs()
{
    auto config = profileConfig();
    auto document = config.profile()->document;
    auto electrical = document.value("electrical").toObject();
    auto inputs = electrical.value("signals").toObject();
    inputs.remove("etcs_power");
    electrical["signals"] = inputs;
    auto branches = electrical.value("branches").toArray();
    for (auto item : branches) {
        auto branch = item.toObject();
        if (branch.value("control") == "etcs_relay" || branch.value("control") == "throttle_drive") {
            branch["control"] = "ignition";
            item = branch;
        }
    }
    electrical["branches"] = branches;
    document["electrical"] = electrical;
    QString error;
    const auto profile = VehicleProfile::parse(document, VehicleKind::AutomaticCar, &error);
    QVERIFY2(profile, qPrintable(error));
    config.setProfile(profile);
    Simulation sim(config);
    sim.driver().ignition = Ignition::On;
    sim.driver().throttlePedal = 0.5;
    sim.run(500);
    QVERIFY(sim.vehicle().throttlePos() > .45);
    QVERIFY(sim.injectFault("el_etcs_motor_n_wire", openCircuit()));
    sim.run(500);
    QVERIFY(std::abs(sim.vehicle().throttlePos() - VehicleModel::kThrottleDefault) < .005);
    QVERIFY(!sim.ecm().dtcs().find(dtc::P2101));
}

void tst_ProfileElectrical::throttleDriveScalesResolvedEmf()
{
    const auto definition = QJsonDocument::fromJson(R"({
        "nodes": {"battery": "Battery", "ground": "Ground", "out": "Output"},
        "branches": [
            {"id": "el_load", "kind": "load", "from": "battery", "to": "ground", "ohms": 6},
            {"id": "el_drive", "kind": "source", "from": "out", "to": "ground", "ohms": 0.1,
             "control": "throttle_drive", "volts": 10,
             "track": {"branch": "el_load", "fullScaleA": 2, "atZeroV": 2, "atFullV": 8},
             "lowSense": {"positive": "battery", "negative": "ground", "belowV": 10}, "lowVolts": 4}
        ]
    })").object();
    ElectricalCircuit circuit(definition);
    const QHash<QString, bool> controls{{"throttle_drive", true}};
    circuit.setLevels({{"throttle_drive", 0.5}});
    circuit.step(0, 12, controls);
    circuit.step(10, 12, controls);
    QVERIFY(std::abs(circuit.voltage("out").value_or(-1) - 4.0) < 1e-6);
    circuit.step(20, 8, controls);
    circuit.step(30, 8, controls);
    QVERIFY(std::abs(circuit.voltage("out").value_or(-1) - 2.0) < 1e-6);
}

void tst_ProfileElectrical::camSensors()
{
    // CMP A is supplied from the charging fuse, CMP B from the injection main relay.
    Simulation sim(profileConfig());
    QVERIFY(sim.sensors().cmpA.config().wired && sim.sensors().cmpB.config().wired);
    QVERIFY(!sim.faultTarget(QStringLiteral("cmp_a"))->faultTypes.contains(FaultType::OpenCircuit));
    sim.driver().ignition = Ignition::On; sim.run(500);
    QVERIFY(*sim.electrical().voltage("cmpa_ig") > 11);
    QVERIFY(*sim.electrical().voltage("cmpb_ig") > 11);
    testutil::startEngine(sim);
    QCOMPARE(sim.sensors().cmpA.value(), sim.vehicle().engineRpm() / 2.0);
    QCOMPARE(sim.sensors().cmpB.value(), sim.vehicle().engineRpm() / 2.0);
    for (const char *pin : {"cmpa_pcm", "cmpb_pcm"}) {
        const double average = *sim.electrical().voltage(pin, "pcm_gnd");
        QVERIFY2(average > 2.2 && average < 2.8, qPrintable(QString::number(average)));
    }
    // A lost CMP A supply: the engine keeps running on the crankshaft sensor and P0340 sets.
    QVERIFY(sim.injectFault("el_cmpa_ig_wire", openCircuit()));
    sim.run(1000);
    QVERIFY(sim.vehicle().engineRunning());
    QVERIFY(*sim.electrical().voltage("cmpa_pcm", "pcm_gnd") > 4.0);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0340));
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0365));
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0335));
    sim.clearFault("el_cmpa_ig_wire");
    QVERIFY(sim.injectFault("el_cmpb_wire", {FaultType::ShortToGround}));
    sim.run(1000);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0365));
    QVERIFY(sim.vehicle().engineRunning());
    // A stall (here: the fuel pump loses its circuit) is not a camshaft sensor fault.
    sim.clearFault("el_cmpb_wire");
    testutil::ignitionCycle(sim);
    testutil::startEngine(sim);
    QVERIFY(sim.injectFault("el_fuel_pump", openCircuit()));
    sim.run(3000);
    QVERIFY(!sim.vehicle().engineRunning());
    QVERIFY(sim.ecm().awake());
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0340) && !sim.ecm().dtcs().testFailed(dtc::P0365));
}

void tst_ProfileElectrical::sharedFuseFeedsCamHeaterAndAlternator()
{
    // One fuse, three symptoms: the charging fuse feeds the alternator IG terminal, CMP sensor A
    // and the secondary HO2S heater.
    Simulation sim(profileConfig());
    testutil::startEngine(sim);
    QVERIFY(!sim.ipc().state().battery);
    QVERIFY(sim.injectFault("el_charge_fuse", openCircuit()));
    sim.run(3000);
    QVERIFY(sim.vehicle().engineRunning());
    QVERIFY(sim.ipc().state().battery);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0340));
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0141));
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0365));
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0135));
}

void tst_ProfileElectrical::knockSensor()
{
    // P0325 is checked at 3,000 rpm or more: below that a dead knock circuit stays silent.
    Simulation sim(profileConfig());
    testutil::startEngine(sim);
    QCOMPARE(sim.sensors().ks.value(), 1.0);
    QVERIFY(sim.sensors().ks.config().unit.isEmpty());
    const double bias = *sim.electrical().voltage("ks_pcm", "pcm_gnd");
    QVERIFY2(bias > 2.2 && bias < 2.9, qPrintable(QString::number(bias)));
    sim.driver().throttlePedal = .5; sim.run(7000);
    QVERIFY(sim.vehicle().engineRpm() > 3000);
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0325));
    sim.driver().throttlePedal = 0.0; sim.run(2000);
    QVERIFY(sim.injectFault("el_ks_wire", openCircuit()));
    sim.run(7000);
    QVERIFY(*sim.electrical().voltage("ks_pcm", "pcm_gnd") > 4.5);
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0325)); // idle: not tested
    sim.driver().throttlePedal = .5; sim.run(7000);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0325));
    sim.driver().throttlePedal = 0.0;
    sim.clearFault("el_ks_wire");
    QVERIFY(sim.injectFault("el_ks_wire", {FaultType::ShortToGround}));
    testutil::ignitionCycle(sim);
    testutil::startEngine(sim);
    sim.driver().throttlePedal = .5; sim.run(7000);
    QVERIFY(*sim.electrical().voltage("ks_pcm", "pcm_gnd") < .1);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0325));
}

void tst_ProfileElectrical::exhaustSensorHeaters_data()
{
    QTest::addColumn<QString>("target");
    QTest::addColumn<int>("fault");
    QTest::addColumn<quint32>("code");
    QTest::addColumn<bool>("keyOn"); // also found with the engine stopped (heater switched off)
    const auto open = static_cast<int>(FaultType::OpenCircuit), shorted = static_cast<int>(FaultType::ShortToGround);
    for (const char *id : {"el_heater_fuse", "el_sub_coil", "el_sub_relay", "el_afs_heater", "el_afs_heater_ctl_wire"})
        QTest::newRow(id) << QString::fromLatin1(id) << open << dtc::P0135 << true;
    QTest::newRow("el_afs_heater_ctl_driver") << QStringLiteral("el_afs_heater_ctl_driver") << open << dtc::P0135 << false;
    QTest::newRow("el_afs_heater_ctl_wire short") << QStringLiteral("el_afs_heater_ctl_wire") << shorted << dtc::P0135 << true;
    for (const char *id : {"el_ho2s_ig_wire", "el_ho2s_heater", "el_ho2s_heater_ctl_wire"})
        QTest::newRow(id) << QString::fromLatin1(id) << open << dtc::P0141 << true;
    QTest::newRow("el_ho2s_heater_ctl_driver") << QStringLiteral("el_ho2s_heater_ctl_driver") << open << dtc::P0141 << false;
}

void tst_ProfileElectrical::exhaustSensorHeaters()
{
    QFETCH(QString, target);
    QFETCH(int, fault);
    QFETCH(quint32, code);
    QFETCH(bool, keyOn);
    {
        // Both heater drivers at battery voltage with the ignition ON (heaters off), low
        // while running. Each heater then draws its supply voltage over its resistance.
        Simulation sim(profileConfig());
        sim.driver().ignition = Ignition::On; sim.run(500);
        QVERIFY(*sim.electrical().voltage("afh_pcm", "pcm_gnd") > 11);
        QVERIFY(*sim.electrical().voltage("ho2sh_pcm", "pcm_gnd") > 11);
        testutil::startEngine(sim);
        QVERIFY(sim.runUntil([&] { return sim.electrical().controlActive("af_heater"); }, 10));
        QVERIFY(*sim.electrical().voltage("afh_pcm", "pcm_gnd") < .5);
        QVERIFY(*sim.electrical().voltage("ho2sh_pcm", "pcm_gnd") < .5);
        const double supply = sim.vehicle().batteryVoltage();
        for (const auto &[consumer, load] : {std::pair{"af_heater", "el_afs_heater"}, std::pair{"ho2s_heater", "el_ho2s_heater"}}) {
            const double amps = *sim.electrical().consumerCurrentA(consumer), ideal = supply / branchNumber(load, "ohms");
            QVERIFY2(amps > .9 * ideal && amps < ideal, qPrintable(QStringLiteral("%1 A, at most %2 A").arg(amps).arg(ideal)));
        }
        QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0135) && !sim.ecm().dtcs().testFailed(dtc::P0141));
    }
    Simulation sim(profileConfig());
    QVERIFY(sim.injectFault(target, {static_cast<FaultType>(fault)}));
    sim.driver().ignition = Ignition::On; sim.run(3000);
    QCOMPARE(sim.ecm().dtcs().testFailed(code), keyOn);
    testutil::startEngine(sim);
    QVERIFY(sim.vehicle().engineRunning());
    if (fault == static_cast<int>(FaultType::OpenCircuit))
        QVERIFY2(sim.ecm().dtcs().testFailed(code), qPrintable(target));
    sim.clearFault(target);
    testutil::ignitionCycle(sim);
    testutil::startEngine(sim);
    QVERIFY(!sim.ecm().dtcs().testFailed(code));
}

void tst_ProfileElectrical::heaterReturnShortsWhileRunning()
{
    for (const auto &[wire, code] : {std::pair{"el_afs_heater_ctl_wire", dtc::P0135},
                                     std::pair{"el_ho2s_heater_ctl_wire", dtc::P0141}}) {
        Simulation sim(profileConfig());
        QVERIFY(sim.injectFault(wire, {FaultType::ShortToGround}));
        testutil::startEngine(sim); // no two-second key-on dwell before cranking
        QVERIFY(sim.ecm().dtcs().testFailed(code));
        sim.clearFault(wire);
        sim.run(2500);
        QVERIFY(!sim.ecm().dtcs().testFailed(code));

        QVERIFY(sim.injectFault(wire, {FaultType::ShortToGround}));
        sim.run(2500);
        QVERIFY(sim.ecm().dtcs().testFailed(code));
        QVERIFY(sim.vehicle().engineRunning());
    }
}

void tst_ProfileElectrical::ignitionCoils()
{
    // The coil relay follows the main relay driver; the PCM pulses each coil's igniter only while the
    // engine turns, and the primary then draws current through the shared coil ground.
    Simulation sim(profileConfig());
    sim.driver().ignition = Ignition::On; sim.run(500);
    for (int c = 1; c <= 4; ++c) {
        const QString supply = QStringLiteral("ign%1_ig").arg(c), trigger = QStringLiteral("ign%1_pcm").arg(c);
        QVERIFY(*sim.electrical().voltage(supply) > 11);
        QVERIFY(std::abs(*sim.electrical().voltage(trigger, "pcm_gnd")) < .1);
        QVERIFY(*sim.electrical().consumerCurrentA(QStringLiteral("ignition_coil_%1").arg(c)) < .001);
    }
    QCOMPARE(testutil::ask(sim, DiagId::EcmRequest, "22 10 46"), testutil::hex("62 10 46 00"));
    testutil::startEngine(sim);
    for (int c = 1; c <= 4; ++c) {
        const double average = *sim.electrical().voltage(QStringLiteral("ign%1_pcm").arg(c), "pcm_gnd");
        QVERIFY2(average > 2.0 && average < 2.6, qPrintable(QString::number(average)));
        QVERIFY(sim.electrical().supplied(QStringLiteral("ignition_coil_%1").arg(c)));
        QVERIFY(!sim.ecm().dtcs().testFailed(dtc::ignitionCoilDtc(c)));
        QCOMPARE(sim.vehicle().misfires(c), quint64(0));
    }
    QCOMPARE(testutil::ask(sim, DiagId::EcmRequest, "22 10 46"), testutil::hex("62 10 46 0F"));
    sim.driver().ignition = Ignition::Off; sim.run(2000);
    QVERIFY(sim.electrical().voltage("ign_feed").value_or(0.0) < .1);
}

void tst_ProfileElectrical::ignitionCoilFaults_data()
{
    QTest::addColumn<QString>("branch"); QTest::addColumn<bool>("shorted"); QTest::addColumn<int>("cylinders");
    for (const char *part : {"ig_wire", "primary", "igniter", "ground", "input", "wire", "drive"})
        QTest::addRow("coil 2 %s open", part) << QStringLiteral("el_ign2_%1").arg(QLatin1String(part)) << false << 0x2;
    QTest::newRow("coil 4 trigger shorted") << "el_ign4_wire" << true << 0x8;
    QTest::newRow("coil 3 supply shorted") << "el_ign3_ig_wire" << true << 0xF; // blows the shared fuse
    for (const char *shared : {"el_ign_fuse", "el_ign_coil", "el_ign_relay", "el_gnd_ign"})
        QTest::addRow("%s open", shared) << QString::fromLatin1(shared) << false << 0xF;
}

void tst_ProfileElectrical::ignitionCoilFaults()
{
    QFETCH(QString, branch); QFETCH(bool, shorted); QFETCH(int, cylinders);
    Simulation sim(profileConfig());
    testutil::startEngine(sim);
    QVERIFY(sim.injectFault(branch, {shorted ? FaultType::ShortToGround : FaultType::OpenCircuit}));
    sim.run(2000);
    const bool all = cylinders == 0xF;
    const auto check = [&] {
        for (int c = 1; c <= 4; ++c) {
            const bool failed = sim.ecm().dtcs().testFailed(dtc::ignitionCoilDtc(c));
            QVERIFY2(failed == bool(cylinders & (1 << (c - 1))), qPrintable(QString::number(c)));
        }
    };
    check();
    QCOMPARE(sim.vehicle().engineRunning(), !all);
    if (!all)
        for (int c = 1; c <= 4; ++c) QCOMPARE(sim.vehicle().misfires(c) > 0, bool(cylinders & (1 << (c - 1))));
    QCOMPARE(sim.electrical().blownFuses(), shorted && all ? QStringList{"el_ign_fuse"} : QStringList());
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0335));
    if (all) {
        // Without spark the engine cranks normally, with fuel, but never starts.
        testutil::ignitionCycle(sim);
        sim.requestEngineStart(); sim.run(2000);
        QVERIFY(sim.vehicle().starterEngaged() && sim.vehicle().fuelPumpAvailable);
        QVERIFY(sim.vehicle().engineRpm() > 100 && !sim.vehicle().engineRunning());
        check();
        sim.run(1500);
    }
    sim.clearFault(branch);
    if (shorted && all) sim.clearFault("el_ign_fuse");
    testutil::ignitionCycle(sim);
    testutil::startEngine(sim);
    cylinders = 0;
    check();
}

void tst_ProfileElectrical::deadCoilsWeakenAndStopTheEngine()
{
    // Each dead cylinder takes a quarter of the torque; fewer than two firing cylinders stall it.
    Simulation healthy(profileConfig()), sim(profileConfig());
    for (Simulation *s : {&healthy, &sim}) { testutil::startEngine(*s); s->driver().throttlePedal = .3; }
    const auto torqueRatio = [&] {
        healthy.run(3000); sim.run(3000);
        return sim.vehicle().engineTorque() / healthy.vehicle().engineTorque();
    };
    QVERIFY(std::abs(torqueRatio() - 1.0) < .01);
    QVERIFY(sim.injectFault("el_ign1_wire", openCircuit()));
    QVERIFY(std::abs(torqueRatio() - .75) < .02);
    QVERIFY(sim.injectFault("el_ign2_wire", openCircuit()));
    QVERIFY(std::abs(torqueRatio() - .5) < .02);
    QVERIFY(sim.vehicle().engineRunning());
    QVERIFY(sim.injectFault("el_ign3_wire", openCircuit()));
    sim.run(2000);
    QVERIFY(!sim.vehicle().engineRunning());
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::ignitionCoilDtc(4)));
}

void tst_ProfileElectrical::coilFaultsCountAsMisfires()
{
    // With the engine OBD pack the misfire monitor sees the dead cylinder too. A misfire without a
    // coil circuit fault (a spark plug, for example) sets no coil code.
    Simulation sim(profileObdConfig());
    testutil::startEngine(sim);
    QVERIFY(sim.injectFault("el_ign2_wire", openCircuit()));
    QVERIFY(sim.runUntil([&] { return sim.ecm().dtcs().testFailed(dtc::misfireDtc(2)); }, 60000));
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::ignitionCoilDtc(2)));
    Simulation plug(profileObdConfig());
    testutil::startEngine(plug);
    QVERIFY(plug.injectFault("ignition_coils", {FaultType::Misfire, 3}));
    QVERIFY(plug.runUntil([&] { return plug.ecm().dtcs().testFailed(dtc::misfireDtc(3)); }, 60000));
    for (int c = 1; c <= 4; ++c) QVERIFY(!plug.ecm().dtcs().testFailed(dtc::ignitionCoilDtc(c)));
}

void tst_ProfileElectrical::throttleCodesFollowTheWiring()
{
    // A wired electronic throttle has its own monitors (P2101/P2118 and the relay checks) in place of
    // P0121; a generic vehicle keeps its P0121 monitor and none of the wired circuit codes.
    Simulation wired(profileConfig());
    QVERIFY(!wired.ecm().dtcs().find(dtc::P0121));
    for (quint32 code : {kEtcsRelayOn, kEtcsRelayOff, dtc::P2101, dtc::P2118, dtc::P0340, dtc::P0365, dtc::P0325, dtc::P0135,
                         dtc::P0141, dtc::ignitionCoilDtc(1), dtc::ignitionCoilDtc(4)})
        QVERIFY(wired.ecm().dtcs().find(code));
    Simulation generic{VehicleConfig()};
    QVERIFY(generic.ecm().dtcs().find(dtc::P0121));
    for (quint32 code : {kEtcsRelayOn, kEtcsRelayOff, dtc::P2101, dtc::P2118, dtc::P0340, dtc::P0365, dtc::P0325, dtc::P0135,
                         dtc::P0141, dtc::ignitionCoilDtc(1), dtc::ignitionCoilDtc(4)})
        QVERIFY(!generic.ecm().dtcs().find(code));
    QVERIFY(!generic.sensors().cmpA.config().fitted && !generic.sensors().ks.config().fitted);
    QVERIFY(!generic.ecm().etcsRelayCommanded());
    generic.driver().ignition = Ignition::On; generic.run(500);
    generic.driver().throttlePedal = .5; generic.run(500);
    QVERIFY(generic.vehicle().throttlePos() > .45);
}

void tst_ProfileElectrical::rejectsInvalidCircuits()
{
    QFile file(QStringLiteral(ECUSIM_SOURCE_DIR "/tests/electrical-conformance.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto cases = QJsonDocument::fromJson(file.readAll()).array();
    // The Python package validator consumes the same mutations.
    const auto edit = [](auto &&self, QJsonValue value, const QJsonArray &path, int depth, const QJsonValue &replacement) -> QJsonValue {
        if (depth == path.size()) return replacement;
        if (path.at(depth).isObject()) { // {"id": ...} selects an array element by its id
            auto array = value.toArray();
            const QString wanted = path.at(depth).toObject().value("id").toString();
            for (int i = 0; i < array.size(); ++i)
                if (array.at(i).toObject().value("id").toString() == wanted) {
                    array[i] = self(self, array.at(i), path, depth + 1, replacement);
                    return array;
                }
            qFatal("Conformance path names unknown id %s", qPrintable(wanted));
        }
        if (path.at(depth).isDouble()) {
            auto array = value.toArray();
            const int index = path.at(depth).toInt();
            array[index] = self(self, array.at(index), path, depth + 1, replacement);
            return array;
        }
        auto object = value.toObject();
        const QString key = path.at(depth).toString();
        object.insert(key, self(self, object.value(key), path, depth + 1, replacement));
        return object;
    };
    for (const auto &value : cases) {
        const auto c = value.toObject();
        const auto json = edit(edit, profileConfig().profile()->document, c.value("path").toArray(), 0, c.value("value")).toObject();
        QString error;
        QVERIFY2(!VehicleProfile::parse(json, VehicleKind::AutomaticCar, &error), qPrintable(c.value("name").toString()));
        QVERIFY(!error.isEmpty());
    }
    // Ignition coils come as a set: four consumers and a driver, or no coil circuit at all.
    const auto coilProfile = [](bool consumers, bool driver) {
        auto json = profileConfig().profile()->document;
        auto electrical = json["electrical"].toObject();
        auto wanted = electrical["consumers"].toObject();
        for (int c = 1; c <= 4 && !consumers; ++c) wanted.remove(QStringLiteral("ignition_coil_%1").arg(c));
        auto branches = electrical["branches"].toArray();
        for (auto &&entry : branches) {
            auto branch = entry.toObject();
            if (driver || branch["control"].toString() != "ignition_coils") continue;
            branch["control"] = "always";
            entry = branch;
        }
        electrical["consumers"] = wanted; electrical["branches"] = branches;
        json["electrical"] = electrical;
        return json;
    };
    for (const auto &[consumers, driver] : {std::pair{false, true}, std::pair{true, false}}) {
        QString error;
        QVERIFY(!VehicleProfile::parse(coilProfile(consumers, driver), VehicleKind::AutomaticCar, &error));
        QVERIFY2(error.contains("Ignition coils"), qPrintable(error));
    }
    QVERIFY(VehicleProfile::parse(coilProfile(false, false), VehicleKind::AutomaticCar, nullptr));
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
    // The engine harness ground is shared by the P/N starter return and the PCM grounds; the engine
    // cable carries both.
    for (const char *id : {"el_main_100", "el_ig_main_50", "el_battery_ground", "el_gnd_engine", "el_engine_ground"})
        QTest::newRow(id) << QString::fromLatin1(id) << false;
    // The pump fuse feeds the PCM ignition input as well as the pump, so it is a PCM supply fault
    // that still cranks.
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
