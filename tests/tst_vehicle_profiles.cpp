#include "TestUtil.h"
#include "sim/ScenarioRunner.h"
using namespace ecusim;
using namespace testutil;

namespace {
VehicleConfig profile(VehicleProfile id) { VehicleConfig config; config.setProfile(id); return config; }
void launch(Simulation &sim) {
    sim.driver().sideStand = false;
    sim.driver().manualGear = 1;
    sim.driver().selector = Selector::D;
    sim.driver().throttlePedal = .45;
    sim.driver().clutch = .5;
    sim.run(6000);
    sim.driver().clutch = 0;
    sim.run(1000);
}
}

class tst_VehicleProfiles : public QObject {
    Q_OBJECT
private slots:
    void manualDrivetrain_data() {
        QTest::addColumn<bool>("bike"); QTest::newRow("civic") << false; QTest::newRow("motorcycle") << true;
    }
    void manualDrivetrain() {
        QFETCH(bool, bike);
        Simulation sim(profile(bike ? VehicleProfile::Motorcycle : VehicleProfile::Civic));
        QVERIFY(!sim.ecu(QStringLiteral("TCM"))); QVERIFY(!sim.sensors().byId(QStringLiteral("tft")));
        startEngine(sim); launch(sim);
        QVERIFY(sim.vehicle().engineRunning()); QVERIFY(sim.vehicle().speedKph() > 15);
        QCOMPARE(sim.signal(QStringLiteral("CurrentGear")), 1.0);
        QVERIFY(!sim.ecm().dtcs().testFailed(dtc::U0101));
        QVERIFY(!sim.bcm().dtcs().testFailed(dtc::U0101));
        QCOMPARE(ask(sim, DiagId::EcmRequest, "22 10 20"), hex("62 10 20 02"));
        sim.driver().clutch = 1; sim.driver().manualGear = 2; sim.run(200);
        QCOMPARE(sim.ipc().state().gear, 2);
        sim.driver().throttlePedal = 0; sim.driver().brakePedal = .8; sim.driver().rearBrake = .8; sim.run(10000);
        QVERIFY(sim.vehicle().speedKph() < 1); QVERIFY(sim.vehicle().engineRunning());
        // Dumping the clutch in sixth at rest stalls; neutral and a new start recover.
        sim.driver().manualGear = 6; sim.driver().clutch = 0; sim.run(3000);
        QVERIFY(!sim.vehicle().engineRunning());
        sim.driver().manualGear = 0; sim.driver().clutch = 1; sim.requestEngineStart(); sim.run(4000);
        QVERIFY(sim.vehicle().engineRunning());
    }
    void motorcycleInterlocksAndCircuitDiagnostics() {
        Simulation sim(profile(VehicleProfile::Motorcycle));
        startEngine(sim);
        sim.driver().manualGear = 1; sim.run(2500);
        QVERIFY(!sim.vehicle().engineRunning()); // stand down in gear
        sim.driver().sideStand = false; sim.driver().clutch = 0;
        sim.requestEngineStart(); sim.run(3500); QVERIFY(!sim.vehicle().engineRunning());
        sim.driver().clutch = 1; sim.requestEngineStart(); sim.run(3500); QVERIFY(sim.vehicle().engineRunning());
        sim.driver().engineStop = true; sim.run(2500); QVERIFY(!sim.vehicle().engineRunning());
        sim.driver().engineStop = false; sim.driver().tippedOver = true;
        sim.requestEngineStart(); sim.run(3500); QVERIFY(!sim.vehicle().engineRunning());
        sim.driver().tippedOver = false; sim.requestEngineStart(); sim.run(3500); QVERIFY(sim.vehicle().engineRunning());
        QVERIFY(sim.injectFault(QStringLiteral("side_stand"), {FaultType::OpenCircuit})); sim.run(2500);
        QVERIFY(!sim.vehicle().engineRunning());
        QVERIFY(sim.ecm().dtcs().status(makeDtc("P1601")) & DtcStatus::Confirmed);
        QVERIFY(ask(sim, DiagId::EcmRequest, "19 02 08").contains(hex("16 01 00")));
        sim.clearFault(QStringLiteral("side_stand")); sim.run(1000);
        QCOMPARE(ask(sim, DiagId::EcmRequest, "14 FF FF FF"), hex("54"));
        sim.requestEngineStart(); sim.run(3500); QVERIFY(sim.vehicle().engineRunning());
        QVERIFY(!sim.ecm().dtcs().testFailed(makeDtc("P1601")));
    }
    void twoWheelAbsAndIndependentBrakes() {
        Simulation sim(profile(VehicleProfile::Motorcycle));
        QVERIFY(!sim.faultTarget(QStringLiteral("wss_fr"))); QVERIFY(!sim.faultTarget(QStringLiteral("wss_rr")));
        QVERIFY(!sim.faultTarget(QStringLiteral("park_brake_switch")));
        startEngine(sim); launch(sim);
        sim.driver().clutch = 1; sim.driver().throttlePedal = 0; sim.driver().surface = 3;
        sim.driver().brakePedal = 0; sim.driver().rearBrake = 1;
        const double speed = sim.vehicle().speedKph(); sim.run(1000);
        QVERIFY(sim.vehicle().speedKph() < speed);
        QVERIFY(!sim.vehicle().wheelLocked(0));
        QVERIFY(sim.abs().absActive());
        sim.driver().rearBrake = 0;
        QVERIFY(sim.injectFault(QStringLiteral("wss_rl"), {FaultType::OpenCircuit})); sim.run(500);
        QVERIFY(sim.abs().dtcs().testFailed(dtc::wheel(2, dtc::FtbOpen)));
        QVERIFY(sim.ipc().state().abs);
        QCOMPARE(sim.signal(QStringLiteral("WheelSpeed_FR_Valid")), 0.0);
        QCOMPARE(sim.signal(QStringLiteral("WheelSpeed_RR_Valid")), 0.0);
        QCOMPARE(ask(sim, DiagId::AbsRequest, "22 30 03"), hex("62 30 03 00 00"));
    }
    void motorcycleEquipmentAndTank() {
        VehicleConfig config = VehicleConfig::fromIds({QStringLiteral("engine_obd"), QStringLiteral("srs"), QStringLiteral("tpms"), QStringLiteral("esc")});
        config.setProfile(VehicleProfile::Motorcycle);
        QCOMPARE(config.ids(), QStringList{QStringLiteral("engine_obd")});
        Simulation sim(config); QVERIFY(!sim.srs()); QVERIFY(!sim.sensors().byId(QStringLiteral("sas")));
        sim.vehicle().setFuelLevel(55); QCOMPARE(sim.vehicle().fuelLevel(), 15.0);
        startEngine(sim);
        QVERIFY(!sim.ecm().dtcs().milRequested());
        const auto fuel = ask(sim, DiagId::EcmRequest, "22 F4 2F");
        QCOMPARE(fuel, hex("62 F4 2F FF"));
    }
};
QTEST_GUILESS_MAIN(tst_VehicleProfiles)
#include "tst_vehicle_profiles.moc"
