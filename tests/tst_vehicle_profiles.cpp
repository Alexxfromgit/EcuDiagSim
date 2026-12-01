// Behaviour of the manual-car and motorcycle simulations: drivetrain, clutch, interlocks,
// two-wheel ABS, cluster and diagnostics. The automatic car is covered by tst_vehicle.
#include "TestUtil.h"
#include "diag/DtcCatalog.h"
#include "sim/ScenarioRunner.h"
#include "vehicle/VehicleParameters.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

using namespace ecusim;
using namespace testutil;

namespace {
VehicleConfig kind(VehicleKind k)
{
    VehicleConfig config;
    config.setKind(k);
    return config;
}

/// Stand up, first gear, a progressive clutch release with some throttle.
void launch(Simulation &sim, double throttle = .45)
{
    sim.driver().sideStand = false;
    sim.driver().clutch = 1;
    sim.driver().manualGear = 1;
    sim.driver().throttlePedal = throttle;
    sim.run(500);
    sim.driver().clutch = .5;
    sim.run(5000);
    sim.driver().clutch = 0;
    sim.run(1000);
}

/// Clutch pulled, shift, clutch released: what a rider or driver does for every gear change.
void shift(Simulation &sim, int gear)
{
    const double throttle = sim.driver().throttlePedal;
    sim.driver().throttlePedal = 0;
    sim.driver().clutch = 1;
    sim.run(200);
    sim.driver().manualGear = gear;
    sim.run(100);
    sim.driver().clutch = 0;
    sim.driver().throttlePedal = throttle;
}
} // namespace

// The car table reproduces the constants the original sedan was built and tested with.
static_assert(kCarParameters.massKg == 1500.0 && kCarParameters.finalDrive == 3.2 && kCarParameters.idleRpm == 800.0);
static_assert(kCarParameters.redlineRpm == 6200.0 && kCarParameters.tankL == 55.0 && kCarParameters.lowFuelL == 7.0);
static_assert(kCarParameters.ratios[1] == 4.17 && kCarParameters.ratios[6] == 0.69 && kCarParameters.reverseRatio == 3.40);
static_assert(kMotorcycleParameters.reverseRatio == 0.0 && !kMotorcycleParameters.wheelFitted[1]
    && !kMotorcycleParameters.wheelFitted[3] && kMotorcycleParameters.separateRearBrake && !kMotorcycleParameters.parkBrake);

class tst_VehicleProfiles : public QObject
{
    Q_OBJECT
private slots:
    void kindIdentifiers();
    void manualDrivetrain_data();
    void manualDrivetrain();
    void clutchSlipLaunchesWithoutStalling_data();
    void clutchSlipLaunchesWithoutStalling();
    void gearingMatchesTheParameterTable_data();
    void gearingMatchesTheParameterTable();
    void motorcyclePerformanceIsPlausible();
    void engineBrakingOnlyWithTheClutchEngaged();
    void manualCarReverseAndParkBrake();
    void motorcycleHasNoReverseOrParkBrake();
    void motorcycleInterlocksAndCircuitDiagnostics();
    void motorcycleStarterRules();
    void riderSwitchCircuitFaultsAreFailSafe_data();
    void riderSwitchCircuitFaultsAreFailSafe();
    void twoWheelAbsAndIndependentBrakes();
    void absDegradedWithOneWheelSensor();
    void motorcycleClusterAndEquipment();
    void motorcycleDiagnosticNames();
    void lessonsDeclareTheirSimulations();
    void gearIsMeasuredBySensor_data();
    void gearIsMeasuredBySensor();
    void noTcmMeansNoTcmCommunicationFault();
    void motorcycleStartPermissionIncludesRunInterlocks();
    void motorcycleIdlesInGearWithTheClutchPulled();
    void motorcycleLoadAndTyreRepairUseItsParameters();
    void absSnapshotNamesOnlyFittedWheels();
    void sequentialShiftsInLessons();
};

void tst_VehicleProfiles::kindIdentifiers()
{
    QCOMPARE(VehicleConfig::kindIds(), (QStringList{"automatic-car", "manual-car", "motorcycle"}));
    for (const QString &id : VehicleConfig::kindIds())
        QCOMPARE(VehicleConfig::kindId(*VehicleConfig::kindFromId(id)), id);
    QVERIFY(!VehicleConfig::kindFromId(QStringLiteral("cbr650r")));
    QVERIFY(!kind(VehicleKind::AutomaticCar).manual());
    QVERIFY(kind(VehicleKind::ManualCar).manual() && !kind(VehicleKind::ManualCar).motorcycle());
    QVERIFY(kind(VehicleKind::Motorcycle).manual() && kind(VehicleKind::Motorcycle).motorcycle());
    QCOMPARE(ScenarioRunner::lessonSimulations({}), QStringList{QStringLiteral("automatic-car")});
}

void tst_VehicleProfiles::manualDrivetrain_data()
{
    QTest::addColumn<bool>("bike");
    QTest::newRow("manual car") << false;
    QTest::newRow("motorcycle") << true;
}

void tst_VehicleProfiles::manualDrivetrain()
{
    QFETCH(bool, bike);
    Simulation sim(kind(bike ? VehicleKind::Motorcycle : VehicleKind::ManualCar));
    QVERIFY(!sim.ecu(QStringLiteral("TCM")));
    QVERIFY(!sim.sensors().byId(QStringLiteral("tft")));
    QCOMPARE(sim.driver().selector, Selector::N);
    startEngine(sim);
    QVERIFY(qAbs(sim.vehicle().engineRpm() - sim.vehicle().idleRpm()) < 60);
    launch(sim);
    QVERIFY(sim.vehicle().engineRunning());
    QVERIFY(sim.vehicle().speedKph() > 15);
    QCOMPARE(sim.signal(QStringLiteral("CurrentGear")), 1.0);
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::U0101)); // no TCM expected, none missed
    QVERIFY(!sim.bcm().dtcs().testFailed(dtc::U0101));
    QVERIFY(!sim.ecm().dtcs().milRequested());
    QCOMPARE(ask(sim, DiagId::EcmRequest, "22 10 20"), hex("62 10 20 02"));
    QCOMPARE(ask(sim, DiagId::EcmRequest, "22 10 21"), hex("62 10 21 00"));
    shift(sim, 2);
    sim.run(500);
    QCOMPARE(sim.ipc().state().gear, 2);
    QVERIFY(!sim.ipc().state().transFault); // no automatic gearbox: no TRANS lamp
    // Stopping with the clutch pulled keeps the engine idling.
    sim.driver().throttlePedal = 0;
    sim.driver().clutch = 1;
    sim.driver().brakePedal = .8;
    sim.driver().rearBrake = .8;
    sim.run(10000);
    QVERIFY(sim.vehicle().speedKph() < 1);
    QVERIFY(sim.vehicle().engineRunning());
    // Dumping the clutch in sixth at rest stalls; neutral and a new start recover.
    sim.driver().manualGear = 6;
    sim.driver().clutch = 0;
    sim.run(3000);
    QVERIFY(!sim.vehicle().engineRunning());
    sim.driver().manualGear = 0;
    sim.driver().clutch = 1;
    sim.requestEngineStart();
    sim.run(4000);
    QVERIFY(sim.vehicle().engineRunning());
}

void tst_VehicleProfiles::clutchSlipLaunchesWithoutStalling_data() { manualDrivetrain_data(); }

void tst_VehicleProfiles::clutchSlipLaunchesWithoutStalling()
{
    QFETCH(bool, bike);
    Simulation sim(kind(bike ? VehicleKind::Motorcycle : VehicleKind::ManualCar));
    startEngine(sim);
    sim.driver().sideStand = false;
    sim.driver().clutch = 1;
    sim.driver().manualGear = 1;
    sim.driver().throttlePedal = .35;
    sim.run(500);
    // Half clutch: the engine stays above idle while the vehicle starts rolling.
    sim.driver().clutch = .55;
    double lowest = 1e9;
    for (int i = 0; i < 40; ++i) {
        sim.run(100);
        lowest = std::min(lowest, sim.vehicle().engineRpm());
    }
    QVERIFY(sim.vehicle().engineRunning());
    QVERIFY2(lowest > sim.vehicle().idleRpm() * .8, qPrintable(QString::number(lowest)));
    QVERIFY(sim.vehicle().speedKph() > 3);
}

void tst_VehicleProfiles::gearingMatchesTheParameterTable_data() { manualDrivetrain_data(); }

void tst_VehicleProfiles::gearingMatchesTheParameterTable()
{
    // With the clutch engaged the engine turns exactly with the wheels in every gear.
    QFETCH(bool, bike);
    Simulation sim(kind(bike ? VehicleKind::Motorcycle : VehicleKind::ManualCar));
    startEngine(sim);
    launch(sim, .3);
    for (int gear = 1; gear <= 4; ++gear) {
        if (gear > 1)
            shift(sim, gear);
        sim.run(3000);
        const double rpm = sim.vehicle().engineRpm();
        const double expected = sim.vehicle().speedKphFor(rpm, gear);
        // Within 10 %: the engine speed lags slightly while accelerating. A wrong ratio table
        // (or none) is off by far more.
        QVERIFY2(qAbs(sim.vehicle().speedKph() - expected) < std::max(2.0, expected * .1),
            qPrintable(QStringLiteral("gear %1: %2 km/h at %3 rpm, expected %4").arg(gear).arg(sim.vehicle().speedKph()).arg(rpm).arg(expected)));
        QVERIFY(rpm <= sim.vehicle().redlineRpm() + 200);
    }
}

void tst_VehicleProfiles::motorcyclePerformanceIsPlausible()
{
    // Illustrative middleweight figures: about 105 km/h at the limiter in first, and a top
    // speed in sixth limited by drag in the 200 - 260 km/h range.
    Simulation sim(kind(VehicleKind::Motorcycle));
    QVERIFY(qAbs(sim.vehicle().speedKphFor(sim.vehicle().redlineRpm(), 1) - 105) < 10);
    startEngine(sim);
    launch(sim, 1.0);
    QVERIFY(sim.runUntil([&] { return sim.vehicle().engineRpm() > 11000; }, 20000));
    QVERIFY(sim.vehicle().speedKph() < 115);
    // Up to fourth the engine still reaches 10 000 rpm; above that drag decides.
    for (int gear = 2; gear <= 6; ++gear) {
        shift(sim, gear);
        const bool revs = sim.runUntil([&] { return sim.vehicle().engineRpm() > 10000; }, 20000);
        if (gear <= 4)
            QVERIFY2(revs, qPrintable(QStringLiteral("gear %1").arg(gear)));
    }
    sim.run(90000);
    const double top = sim.vehicle().speedKph();
    QVERIFY2(top > 200 && top < 260, qPrintable(QString::number(top)));
    QVERIFY(sim.vehicle().engineRpm() <= sim.vehicle().redlineRpm() + 200);
}

void tst_VehicleProfiles::engineBrakingOnlyWithTheClutchEngaged()
{
    Simulation sim(kind(VehicleKind::Motorcycle));
    startEngine(sim);
    launch(sim, .6);
    shift(sim, 2);
    QVERIFY(sim.runUntil([&] { return sim.vehicle().speedKph() > 60; }, 30000));
    sim.driver().throttlePedal = 0;
    const double engaged = sim.vehicle().speedKph();
    sim.run(2000);
    const double engagedLoss = engaged - sim.vehicle().speedKph();
    sim.driver().clutch = 1;
    const double coasting = sim.vehicle().speedKph();
    sim.run(2000);
    const double coastLoss = coasting - sim.vehicle().speedKph();
    QVERIFY2(engagedLoss > coastLoss * 1.3, qPrintable(QStringLiteral("%1 vs %2").arg(engagedLoss).arg(coastLoss)));
    QVERIFY(engagedLoss < 25); // engine braking slows, it does not stop the bike
    QVERIFY(sim.vehicle().engineRunning());
}

void tst_VehicleProfiles::manualCarReverseAndParkBrake()
{
    Simulation sim(kind(VehicleKind::ManualCar));
    QVERIFY(sim.vehicle().params().reverseRatio > 0);
    startEngine(sim);
    sim.driver().clutch = 1;
    sim.driver().manualGear = -1;
    sim.driver().throttlePedal = .3;
    sim.run(300);
    sim.driver().clutch = .5;
    sim.run(4000);
    sim.driver().clutch = 0;
    sim.run(1000);
    QVERIFY(sim.vehicle().velocityKph() < -3); // rolling backwards
    QCOMPARE(sim.signal(QStringLiteral("CurrentGear")), 7.0); // reverse, as the automatic reports it
    QCOMPARE(ask(sim, DiagId::EcmRequest, "22 10 20"), hex("62 10 20 00"));
    sim.driver().clutch = 1;
    sim.driver().throttlePedal = 0;
    sim.driver().parkBrake = true;
    sim.run(6000);
    QVERIFY(sim.vehicle().parkBrakeApplied());
    QVERIFY(qAbs(sim.vehicle().speedKph()) < .5);
}

void tst_VehicleProfiles::motorcycleHasNoReverseOrParkBrake()
{
    Simulation sim(kind(VehicleKind::Motorcycle));
    startEngine(sim);
    sim.driver().clutch = 1;
    sim.driver().manualGear = -1; // not fitted: the gearbox stays in neutral
    sim.driver().parkBrake = true;
    sim.run(500);
    QCOMPARE(sim.vehicle().engagedGear(), 0);
    QVERIFY(!sim.vehicle().parkBrakeApplied());
    QVERIFY(!sim.faultTarget(QStringLiteral("park_brake_switch")));
    QVERIFY(!sim.ipc().state().parkBrake);
    QVERIFY(!sim.ipc().state().tcs);
}

void tst_VehicleProfiles::motorcycleInterlocksAndCircuitDiagnostics()
{
    Simulation sim(kind(VehicleKind::Motorcycle));
    startEngine(sim); // neutral with the stand down: idling is permitted
    QVERIFY(sim.vehicle().engineRunning());
    sim.driver().manualGear = 1;
    sim.run(2500);
    QVERIFY(!sim.vehicle().engineRunning()); // stand down in gear
    sim.driver().sideStand = false;
    sim.driver().clutch = 0;
    sim.requestEngineStart();
    sim.run(3500);
    QVERIFY(!sim.vehicle().engineRunning()); // in gear without the clutch lever pulled
    sim.driver().clutch = 1;
    sim.requestEngineStart();
    sim.run(3500);
    QVERIFY(sim.vehicle().engineRunning());
    sim.driver().engineStop = true;
    sim.run(2500);
    QVERIFY(!sim.vehicle().engineRunning());
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P1603)); // a switch in STOP is not a circuit fault
    sim.driver().engineStop = false;
    sim.driver().tippedOver = true;
    sim.requestEngineStart();
    sim.run(3500);
    QVERIFY(!sim.vehicle().engineRunning());
    sim.driver().tippedOver = false;
    sim.requestEngineStart();
    sim.run(3500);
    QVERIFY(sim.vehicle().engineRunning());
    QVERIFY(sim.injectFault(QStringLiteral("side_stand"), {FaultType::OpenCircuit}));
    sim.run(2500);
    QVERIFY(!sim.vehicle().engineRunning()); // an open stand circuit counts as "stand down"
    QVERIFY(sim.ecm().dtcs().status(dtc::P1601) & DtcStatus::Confirmed);
    QVERIFY(ask(sim, DiagId::EcmRequest, "19 02 08").contains(hex("16 01 00")));
    sim.clearFault(QStringLiteral("side_stand"));
    sim.run(1000);
    QCOMPARE(ask(sim, DiagId::EcmRequest, "14 FF FF FF"), hex("54"));
    sim.requestEngineStart();
    sim.run(3500);
    QVERIFY(sim.vehicle().engineRunning());
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P1601));
}

void tst_VehicleProfiles::motorcycleStarterRules()
{
    // Neutral always cranks; in gear only with the stand up and the clutch lever pulled.
    struct Case { int gear; bool stand; double clutch; bool starts; };
    for (const Case c : {Case{0, true, 0, true}, Case{1, true, 1, false}, Case{1, false, 0, false}, Case{1, false, 1, true}}) {
        Simulation sim(kind(VehicleKind::Motorcycle));
        sim.driver().ignition = Ignition::On;
        sim.driver().manualGear = c.gear;
        sim.driver().sideStand = c.stand;
        sim.driver().clutch = c.clutch;
        sim.vehicle().setCoolantTemp(88);
        sim.run(500);
        sim.requestEngineStart();
        sim.run(3500);
        QVERIFY2(sim.vehicle().engineRunning() == c.starts,
            qPrintable(QStringLiteral("gear %1 stand %2 clutch %3").arg(c.gear).arg(c.stand).arg(c.clutch)));
        QCOMPARE(ask(sim, DiagId::EcmRequest, "22 10 25"), c.starts ? hex("62 10 25 01") : hex("62 10 25 00"));
    }
}

void tst_VehicleProfiles::riderSwitchCircuitFaultsAreFailSafe_data()
{
    QTest::addColumn<QString>("target");
    QTest::addColumn<quint32>("code");
    QTest::addColumn<bool>("runsInNeutral");
    QTest::newRow("clutch switch") << "clutch_switch" << dtc::P1602 << true;
    QTest::newRow("engine stop switch") << "engine_stop" << dtc::P1603 << false;
    QTest::newRow("tip-over sensor") << "tilt" << dtc::P1604 << false;
}

void tst_VehicleProfiles::riderSwitchCircuitFaultsAreFailSafe()
{
    // A broken wire never lets the engine run unsafely; each circuit stores its own code.
    QFETCH(QString, target);
    QFETCH(quint32, code);
    QFETCH(bool, runsInNeutral);
    Simulation sim(kind(VehicleKind::Motorcycle));
    startEngine(sim);
    QVERIFY(sim.injectFault(target, {FaultType::OpenCircuit}));
    sim.run(2500);
    QVERIFY(sim.ecm().dtcs().status(code) & DtcStatus::Confirmed);
    QCOMPARE(sim.vehicle().engineRunning(), runsInNeutral);
    if (runsInNeutral) {
        // Without a clutch signal the bike can only be started in neutral.
        sim.driver().ignition = Ignition::Off;
        sim.run(500);
        sim.driver().sideStand = false;
        sim.driver().clutch = 1;
        sim.driver().manualGear = 1;
        sim.requestEngineStart();
        sim.run(3500);
        QVERIFY(!sim.vehicle().engineRunning());
    }
}

void tst_VehicleProfiles::twoWheelAbsAndIndependentBrakes()
{
    Simulation sim(kind(VehicleKind::Motorcycle));
    QVERIFY(!sim.faultTarget(QStringLiteral("wss_fr")));
    QVERIFY(!sim.faultTarget(QStringLiteral("wss_rr")));
    startEngine(sim);
    launch(sim, .6);
    shift(sim, 2);
    QVERIFY(sim.runUntil([&] { return sim.vehicle().speedKph() > 50; }, 30000));
    sim.driver().clutch = 1;
    sim.driver().throttlePedal = 0;
    sim.driver().surface = 3;
    // Rear pedal only on ice: ABS works the rear channel, the front wheel keeps rolling.
    sim.driver().rearBrake = 1;
    const double speed = sim.vehicle().speedKph();
    sim.run(1000);
    QVERIFY(sim.vehicle().speedKph() < speed);
    QVERIFY(sim.abs().absActive());
    QVERIFY(!sim.vehicle().wheelLocked(2));
    QVERIFY(qAbs(sim.vehicle().wheelSpeedKph(0) - sim.vehicle().speedKph()) < 2);
    // Front lever only.
    sim.driver().rearBrake = 0;
    sim.driver().brakePedal = 1;
    sim.run(500);
    QVERIFY(!sim.vehicle().wheelLocked(0));
    QVERIFY(qAbs(sim.vehicle().wheelSpeedKph(2) - sim.vehicle().speedKph()) < 2);
    QCOMPARE(sim.signal(QStringLiteral("WheelSpeed_FR_Valid")), 0.0); // unused slots
    QCOMPARE(sim.signal(QStringLiteral("WheelSpeed_RR_Valid")), 0.0);
    QVERIFY(!sim.ipc().state().abs);
}

void tst_VehicleProfiles::absDegradedWithOneWheelSensor()
{
    Simulation sim(kind(VehicleKind::Motorcycle));
    startEngine(sim);
    launch(sim, .6);
    shift(sim, 2);
    QVERIFY(sim.runUntil([&] { return sim.vehicle().speedKph() > 50; }, 30000));
    QVERIFY(sim.injectFault(QStringLiteral("wss_rl"), {FaultType::OpenCircuit}));
    sim.run(500);
    QVERIFY(sim.abs().dtcs().testFailed(dtc::wheel(2, dtc::FtbOpen)));
    QVERIFY(sim.ipc().state().abs);
    QCOMPARE(ask(sim, DiagId::AbsRequest, "22 30 03"), hex("62 30 03 00 00"));
    // The remaining front sensor still gives the vehicle speed.
    QVERIFY(sim.signal(QStringLiteral("VehicleSpeed")) > 40);
    // Without ABS a full rear pedal on ice locks the rear wheel.
    sim.driver().clutch = 1;
    sim.driver().throttlePedal = 0;
    sim.driver().surface = 3;
    sim.driver().rearBrake = 1;
    sim.run(300);
    QVERIFY(!sim.abs().absActive());
    QVERIFY(sim.vehicle().wheelLocked(2));
}

void tst_VehicleProfiles::motorcycleClusterAndEquipment()
{
    VehicleConfig config = VehicleConfig::fromIds({QStringLiteral("engine_obd"), QStringLiteral("srs"), QStringLiteral("tpms"), QStringLiteral("esc")});
    config.setKind(VehicleKind::Motorcycle);
    QCOMPARE(config.ids(), QStringList{QStringLiteral("engine_obd")});
    Simulation sim(config);
    QVERIFY(!sim.srs());
    QVERIFY(!sim.sensors().byId(QStringLiteral("sas")));
    QCOMPARE(sim.vehicle().fuelLevel(), kMotorcycleParameters.startFuelL);
    sim.vehicle().setFuelLevel(55);
    QCOMPARE(sim.vehicle().fuelLevel(), 15.0);
    startEngine(sim);
    QVERIFY(!sim.ecm().dtcs().milRequested());
    QCOMPARE(ask(sim, DiagId::EcmRequest, "22 F4 2F"), hex("62 F4 2F FF")); // full tank = 100 %
    QVERIFY(!sim.ipc().state().lowFuel);
    sim.vehicle().setFuelLevel(2.5); // below the 3 l reserve
    sim.run(12000);                  // the ECM damps the level against sloshing (3 s)
    QVERIFY(sim.ipc().state().lowFuel);
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0101)); // MAF model scaled to the 650 cc engine
}

void tst_VehicleProfiles::motorcycleDiagnosticNames()
{
    using namespace dtc;
    QCOMPARE(dtcDescription(wheel(0, FtbOpen), VehicleKind::Motorcycle), QStringLiteral("Front wheel speed sensor"));
    QCOMPARE(dtcDescription(wheel(2, FtbOpen), VehicleKind::Motorcycle), QStringLiteral("Rear wheel speed sensor"));
    QCOMPARE(dtcDescription(wheel(2, FtbOpen), VehicleKind::ManualCar), QStringLiteral("Left rear wheel speed sensor"));
    QVERIFY(dtcDescription(P1601).contains(QStringLiteral("Side stand")));
    Simulation sim(kind(VehicleKind::Motorcycle));
    QCOMPARE(sim.sensors().wss[0].config().name, QStringLiteral("Front wheel speed sensor"));
    QVERIFY(sim.faultTarget(QStringLiteral("bulb_low_left"))->name.contains(QStringLiteral("Headlamp")));
    for (const QString &id : QStringList{"side_stand", "clutch_switch", "engine_stop", "tilt"})
        QVERIFY2(sim.sensors().byId(id), qPrintable(id));
    Simulation car(kind(VehicleKind::ManualCar));
    QVERIFY(!car.sensors().byId(QStringLiteral("side_stand"))); // rider switches only on the bike
}

void tst_VehicleProfiles::gearIsMeasuredBySensor_data()
{
    QTest::addColumn<VehicleKind>("simulation");
    QTest::newRow("manual car") << VehicleKind::ManualCar;
    QTest::newRow("motorcycle") << VehicleKind::Motorcycle;
}

// The ECM reads the gear through the gear position sensor (never the plant), for CAN, DID 0x1020
// and the neutral interlock; a manual gearbox has no fluid temperature sensor.
void tst_VehicleProfiles::gearIsMeasuredBySensor()
{
    QFETCH(VehicleKind, simulation);
    Simulation sim(kind(simulation));
    QVERIFY(sim.sensors().byId(QStringLiteral("gear_position")));
    QVERIFY(!sim.sensors().byId(QStringLiteral("tft")));
    startEngine(sim); // neutral; on the motorcycle with the stand down
    QVERIFY(sim.vehicle().engineRunning());
    QCOMPARE(sim.signal(QStringLiteral("CurrentGear"), -1), 0.0);
    QVERIFY(sim.signal(QStringLiteral("TransTemp")) > 214.0); // raw 0xFF: not available
    QCOMPARE(ask(sim, DiagId::EcmRequest, "22 10 20"), hex("62 10 20 01"));
    QVERIFY(sim.injectFault(QStringLiteral("gear_position"), {FaultType::OpenCircuit}));
    sim.run(1000);
    QVERIFY(sim.ecm().dtcs().testFailed(dtc::P0914));
    QCOMPARE(sim.signal(QStringLiteral("CurrentGear"), -1), 15.0); // invalid, not "neutral"
    QCOMPARE(ask(sim, DiagId::EcmRequest, "22 10 20"), hex("62 10 20 FF"));
    if (simulation == VehicleKind::Motorcycle) {
        // Stand down and the gear unknown: the engine must not run (it might be in gear).
        QVERIFY(!sim.vehicle().engineRunning());
    }
    QVERIFY(!sim.ipc().state().transFault);
    sim.clearFault(QStringLiteral("gear_position"));
    sim.run(500);
    QCOMPARE(sim.signal(QStringLiteral("CurrentGear"), -1), 0.0);
    QVERIFY(!sim.ecm().dtcs().testFailed(dtc::P0914));

    Simulation sedan;
    QVERIFY(!sedan.sensors().byId(QStringLiteral("gear_position"))); // the automatic has a TCM
}

void tst_VehicleProfiles::noTcmMeansNoTcmCommunicationFault()
{
    // U0101-87: U = 11, 0x0101 -> C1 01 87. Only a vehicle with a TCM can lose it.
    Simulation manual(kind(VehicleKind::ManualCar));
    startEngine(manual);
    QVERIFY(!ask(manual, DiagId::BcmRequest, "19 0A").contains(hex("C1 01 87")));
    QVERIFY(manual.injectFault(QStringLiteral("ecm"), {FaultType::PowerLoss}));
    manual.run(3000); // the ECM's gearbox status frame stops too
    QVERIFY(!manual.bcm().dtcs().testFailed(dtc::U0101));

    Simulation sedan;
    startEngine(sedan);
    QVERIFY(ask(sedan, DiagId::BcmRequest, "19 0A").contains(hex("C1 01 87")));
}

void tst_VehicleProfiles::motorcycleStartPermissionIncludesRunInterlocks()
{
    Simulation sim(kind(VehicleKind::Motorcycle));
    sim.driver().ignition = Ignition::On;
    sim.run(500);
    QCOMPARE(ask(sim, DiagId::EcmRequest, "22 10 25"), hex("62 10 25 01")); // neutral
    sim.driver().engineStop = true; // the starter interlock alone would still permit cranking
    sim.run(200);
    QCOMPARE(ask(sim, DiagId::EcmRequest, "22 10 25"), hex("62 10 25 00"));
    sim.driver().engineStop = false;
    sim.driver().tippedOver = true;
    sim.run(200);
    QCOMPARE(ask(sim, DiagId::EcmRequest, "22 10 25"), hex("62 10 25 00"));
}

void tst_VehicleProfiles::motorcycleIdlesInGearWithTheClutchPulled()
{
    // 1300 rpm idle: the overrun fuel cut-off must sit above it, or the engine idles on no fuel.
    static_assert(kMotorcycleParameters.fuelCutRpm > kMotorcycleParameters.idleHoldRpm);
    static_assert(kCarParameters.fuelCutRpm == 1300.0); // the sedan's original value
    Simulation sim(kind(VehicleKind::Motorcycle));
    startEngine(sim);
    sim.driver().sideStand = false;
    sim.driver().clutch = 1;
    sim.run(200);
    sim.driver().manualGear = 1;
    sim.run(10000);
    QVERIFY(sim.vehicle().engineRunning());
    QVERIFY2(sim.vehicle().fuelRateLph() > 0.0, "idling in gear with the clutch pulled must use fuel");
}

void tst_VehicleProfiles::motorcycleLoadAndTyreRepairUseItsParameters()
{
    Simulation sim(kind(VehicleKind::Motorcycle));
    startEngine(sim);
    launch(sim, 1.0);
    // PID 04 is the torque against this engine's peak (64 Nm), not the car's 260 Nm.
    const QByteArray load = ask(sim, DiagId::EcmRequest, "01 04");
    QCOMPARE(load.size(), 3);
    const double expected = sim.vehicle().engineTorque() / kMotorcycleParameters.peakTorqueNm * 255.0;
    QVERIFY2(std::abs(static_cast<quint8>(load.at(2)) - expected) < 40.0, qPrintable(QString::number(expected)));
    QVERIFY(static_cast<quint8>(load.at(2)) > 0x50); // a 260 Nm scale capped it at 0x3E (25 %)
    // A repaired tyre is inflated to the motorcycle's own placard pressure.
    QVERIFY(sim.injectFault(QStringLiteral("tyres"), Fault{FaultType::Leak, 2.0, 0.0, true}));
    sim.run(30000);
    QVERIFY(sim.vehicle().tyrePressureCold(2) < kMotorcycleParameters.placardBar);
    sim.clearFault(QStringLiteral("tyres"));
    QCOMPARE(sim.vehicle().tyrePressureCold(2), kMotorcycleParameters.placardBar);
}

void tst_VehicleProfiles::absSnapshotNamesOnlyFittedWheels()
{
    // Freeze frame of C0045-13 (rear wheel open): F40D, 3001 (front), 3003 (rear), F442 only.
    Simulation sim(kind(VehicleKind::Motorcycle));
    sim.driver().ignition = Ignition::On;
    sim.run(1000);
    QVERIFY(sim.injectFault(QStringLiteral("wss_rl"), {FaultType::OpenCircuit}));
    sim.run(1000);
    const QByteArray record = ask(sim, DiagId::AbsRequest, "19 04 40 45 13 FF");
    QVERIFY2(record.startsWith(hex("59 04 40 45 13")), record.toHex(' ').constData());
    QVERIFY(record.contains(hex("30 01 00 00")) && record.contains(hex("30 03 00 00")));
    QVERIFY(!record.contains(hex("30 02")) && !record.contains(hex("30 04")));
}

void tst_VehicleProfiles::sequentialShiftsInLessons()
{
    static_assert(shiftReachable(kMotorcycleParameters, 0, 1) && shiftReachable(kMotorcycleParameters, 1, 2)
        && shiftReachable(kMotorcycleParameters, 0, 2) && shiftReachable(kMotorcycleParameters, 5, 6));
    static_assert(!shiftReachable(kMotorcycleParameters, 0, 6) && !shiftReachable(kMotorcycleParameters, 1, 3)
        && !shiftReachable(kMotorcycleParameters, 4, 2));
    static_assert(shiftReachable(kCarParameters, 0, 6) && shiftReachable(kCarParameters, 1, -1));
    Simulation sim(kind(VehicleKind::Motorcycle));
    const QByteArray lesson = R"({"name":"Skip","simulations":["motorcycle"],"steps":[
        {"action":"ignition","value":"on"},{"action":"clutch","value":100},{"action":"manualGear","value":6}]})";
    QString error;
    QVERIFY2(sim.scenario().loadJson(lesson, &error), qPrintable(error));
    sim.scenario().start();
    sim.run(2000);
    QCOMPARE(sim.driver().manualGear, 0); // neutral to sixth is five lever strokes, not one
    QCOMPARE(sim.scenario().state(), ScenarioRunner::State::Failed);
}

void tst_VehicleProfiles::lessonsDeclareTheirSimulations()
{
    const QDir dir(QStringLiteral(":/ecusim/scenarios"));
    int manual = 0, bike = 0;
    for (const QString &file : dir.entryList({QStringLiteral("*.json")}, QDir::Files)) {
        QFile f(dir.filePath(file));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject lesson = QJsonDocument::fromJson(f.readAll()).object();
        QVERIFY2(!lesson.contains(QLatin1String("profiles")), qPrintable(file));
        for (const QString &k : ScenarioRunner::lessonSimulations(lesson))
            QVERIFY2(VehicleConfig::kindFromId(k), qPrintable(file + u' ' + k));
        manual += ScenarioRunner::lessonSimulations(lesson).contains(QStringLiteral("manual-car"));
        bike += ScenarioRunner::lessonSimulations(lesson).contains(QStringLiteral("motorcycle"));
    }
    QVERIFY(manual >= 4);
    QVERIFY(bike >= 8);
}

QTEST_GUILESS_MAIN(tst_VehicleProfiles)
#include "tst_vehicle_profiles.moc"
