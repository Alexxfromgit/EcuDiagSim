#include "ecu/Ecus.h"
#include "vehicle/ElectricalCircuit.h"

#include <algorithm>
#include <cmath>

namespace ecusim {
namespace {
/// TCM_Status.TransTemp "not available": raw 0xFF (offset -40 degC), see resources/dbc/vehicle.dbc.
constexpr double kTransTempNotAvailable = 215.0;
/// A monitor whose manufacturer-specific code and title come from the vehicle profile; the
/// profile loader guarantees the code exists when the monitor's signal is wired.
DtcDefinition profileDtcDef(const ElectricalCircuit &circuit, const QString &monitor, int failThreshold)
{
    const auto assigned = circuit.dtc(monitor);
    DtcDefinition d = dtcDef(assigned ? assigned->code : 0, failThreshold, true);
    if (assigned) d.text = assigned->title;
    return d;
}
/// Circuit-range checks. Generic sensors use a 0.2 / 4.8 V window. Sensors wired through a
/// sourced circuit use their own inclusive limits (the profile's lowV / highV), defaulting to an
/// estimated 0.08 / 4.92 V.
bool rangeLow(const Sensor &s) { return s.config().wired ? s.voltage() <= s.config().lowVolts : s.voltage() < 0.2; }
bool rangeHigh(const Sensor &s) { return s.config().wired ? s.voltage() >= s.config().highVolts : s.voltage() > 4.8; }
} // namespace

quint8 crc8J1850(const QByteArray &data)
{
    quint8 crc = 0xFF;
    for (const char c : data) {
        crc ^= static_cast<quint8>(c);
        for (int bit = 0; bit < 8; ++bit)
            crc = static_cast<quint8>((crc & 0x80) ? ((crc << 1) ^ 0x1D) : (crc << 1));
    }
    return static_cast<quint8>(crc ^ 0xFF);
}

Ecm::Ecm(SimContext &ctx)
    : Ecu(ctx, {QStringLiteral("ECM"), QStringLiteral("Engine control module"), DiagId::EcmRequest, false, true,
               QStringLiteral("ECM_2.4.1"), QStringLiteral("0261S10042")})
{
    using namespace dtc;
    subscribe(msg::AbsWheelSpeeds, 100);
    subscribe(msg::AbsStatus, 200, U0121);
    if (!ctx.config.manual()) subscribe(msg::TcmStatus, 200, U0101);
    subscribe(msg::BcmStatus, 500, U0140);
    subscribe(msg::SrsStatus, 500);
    subscribe(msg::AbsChassis, 200);

    auto &d = dtcs();
    d.define(dtcDef(P0116, 3, true, 2));
    d.define(dtcDef(P0117, 5, true));
    d.define(dtcDef(P0118, 5, true));
    // A wired electronic throttle has its own throttle monitors (P2101/P2118) in place of P0121.
    const auto &power = ctx.vehicle.pcmPower;
    if (!power.etcsWired) d.define(dtcDef(P0121, 50, true, 2));
    d.define(dtcDef(P0122, 20, true));
    d.define(dtcDef(P0123, 20, true));
    d.define(dtcDef(P0217, 30, true));
    d.define(dtcDef(P0335, 10, true));
    d.define(dtcDef(P0562, 30, true));
    if (ctx.vehicle.chargingSignals.eldWired) {
        // Electrical load detector circuit low/high: manufacturer-specific codes from the profile.
        const auto low = profileDtcDef(ctx.electrical, QStringLiteral("eld_low"), 30);
        const auto high = profileDtcDef(ctx.electrical, QStringLiteral("eld_high"), 30);
        m_eldLowCode = low.code;
        m_eldHighCode = high.code;
        d.define(low);
        d.define(high);
    }
    // Sensors read through a vehicle circuit: SAE J2012 circuit codes, only for wired inputs.
    const auto circuitWired = [](const Sensor &s) { return s.config().wired; };
    if (circuitWired(ctx.sensors.map)) { d.define(dtcDef(P0107, 20, true)); d.define(dtcDef(P0108, 20, true)); }
    if (circuitWired(ctx.sensors.iat)) { d.define(dtcDef(P0112, 20, true)); d.define(dtcDef(P0113, 20, true)); }
    if (circuitWired(ctx.sensors.tpsB)) {
        d.define(dtcDef(P0222, 20, true)); d.define(dtcDef(P0223, 20, true)); d.define(dtcDef(P2135, 50, true));
    }
    if (circuitWired(ctx.sensors.appA)) { d.define(dtcDef(P2122, 20, true)); d.define(dtcDef(P2123, 20, true)); }
    if (circuitWired(ctx.sensors.appB)) { d.define(dtcDef(P2127, 20, true)); d.define(dtcDef(P2128, 20, true)); }
    if (circuitWired(ctx.sensors.appA) && circuitWired(ctx.sensors.appB)) d.define(dtcDef(P2138, 50, true));
    if (circuitWired(ctx.sensors.ect2)) { d.define(dtcDef(P2184, 20, true)); d.define(dtcDef(P2185, 20, true)); }
    if (circuitWired(ctx.sensors.cmpA)) d.define(dtcDef(P0340, 10, true));
    if (circuitWired(ctx.sensors.cmpB)) d.define(dtcDef(P0365, 10, true));
    if (circuitWired(ctx.sensors.ks)) d.define(dtcDef(P0325, 50, true));
    if (power.etcsWired) {
        // Throttle control relay stuck on / off: manufacturer-specific codes from the profile.
        const auto relayOn = profileDtcDef(ctx.electrical, QStringLiteral("etcs_relay_on"), 3);
        const auto relayOff = profileDtcDef(ctx.electrical, QStringLiteral("etcs_relay_off"), 50);
        m_etcsRelayOnCode = relayOn.code;
        m_etcsRelayOffCode = relayOff.code;
        d.define(relayOn);
        d.define(relayOff);
        d.define(dtcDef(P2101, 50, true));
        d.define(dtcDef(P2118, 20, true));
    }
    if (power.afHeaterWired) d.define(dtcDef(P0135, 20, true));
    if (power.ho2sHeaterWired) d.define(dtcDef(P0141, 20, true));
    if (power.ignitionCoilsWired)
        for (int c = 1; c <= 4; ++c) d.define(dtcDef(ignitionCoilDtc(c), 20, true));
    if (!ctx.config.manual()) d.define(dtcDef(P0700, 3, true));
    d.define(dtcDef(P2176, 20, true));
    d.define(dtcDef(P0462, 20, true));
    d.define(dtcDef(P0463, 20, true));
    if (ctx.sensors.eop.config().fitted) { // a wired oil pressure switch has no circuit codes
        d.define(dtcDef(P0522, 20));
        d.define(dtcDef(P0523, 20));
        d.define(dtcDef(P0524, 20));
    }
    if (!ctx.config.manual()) d.define(networkDtc(U0101));
    d.define(networkDtc(U0121));
    d.define(networkDtc(U0140));
    d.define(networkDtc(U0415Counter, 10));
    d.define(networkDtc(U0415Checksum, 10));

    if (ctx.config.manual()) {
        d.define(dtcDef(P0914, 20, true));
        every(10, [this] { dtcs().report(dtc::P0914, !measuredGear()); });
    }
    if (ctx.config.motorcycle()) {
        for (quint32 code : {P1601, P1602, P1603, P1604})
            d.define(dtcDef(code, 20, true));
        every(10, [this] { riderInterlocks10ms(); });
    }
    // Manual vehicles report gearbox state from the ECM; no automatic transmission ECU is fitted.
    // The gear is what the gear position sensor measures: 15 = invalid while its circuit is
    // faulty. A manual gearbox has no fluid temperature sensor: TransTemp is sent as not
    // available (raw 0xFF, see resources/dbc/vehicle.dbc).
    if (ctx.config.manual()) every(20, [this] {
        const std::optional<int> gear = measuredGear();
        const int code = !gear ? 15 : *gear < 0 ? 7 : *gear;
        send(msg::TcmStatus, {{QStringLiteral("CurrentGear"), code}, {QStringLiteral("TargetGear"), code},
            {QStringLiteral("GearSelector"), !gear ? 2 : *gear < 0 ? 1 : *gear > 0 ? 3 : 2},
            {QStringLiteral("ShiftInProgress"), 0}, {QStringLiteral("LimpMode"), 0},
            {QStringLiteral("TcmMilReq"), 0}, {QStringLiteral("TransTemp"), kTransTempNotAvailable}});
    });

    // --- OBD-II Mode 01 PIDs (encodings per SAE J1979) ---
    auto &s = diag();
    if (ctx.config.manual()) {
        // 0 reverse, 1 neutral, 2..7 gears 1..6, 0xFF unknown (gear position circuit fault)
        s.addDid(0x1020, [this] {
            const std::optional<int> gear = measuredGear();
            return gear ? encU8(*gear + 1) : encU8(0xFF);
        });
        s.addDid(0x1021, [this] { return encU8(m_ctx.driver.clutch * 100); });
    }
    if (ctx.config.motorcycle()) {
        s.addDid(0x1022, [this] { return encU8(m_ctx.sensors.stand.value() > .5); });
        s.addDid(0x1023, [this] { return encU8(m_ctx.sensors.stopSwitch.value() > .5); });
        s.addDid(0x1024, [this] { return encU8(m_ctx.sensors.tilt.value() > .5); });
        // Start permitted: the plant cranks only with both the start and the run interlock.
        s.addDid(0x1025, [this] { return encU8(m_ctx.vehicle.starterAllowed && m_ctx.vehicle.runAllowed); });
    }
    s.addObdPid(0x01, [this] {
        int count = 0;
        for (const DtcEntry *e : dtcs().matching(DtcStatus::Confirmed))
            count += e->def.emissionRelevant ? 1 : 0;
        QByteArray a;
        a.append(static_cast<char>((m_mil ? 0x80 : 0x00) | std::min(count, 127)));
        a.append(static_cast<char>(0x07)); // misfire, fuel system, components monitors supported
        a.append(2, '\0');
        return a;
    });
    // Load against this engine's peak torque: 260 Nm on the generic car (the original scale), the
    // motorcycle's or a sourced profile's own value otherwise.
    s.addObdPid(0x04, [this] { return encU8(m_ctx.vehicle.engineTorque() / m_ctx.vehicle.params().peakTorqueNm * 255.0); });
    s.addObdPid(0x05, [this] { return encU8(m_coolant + 40.0); });
    s.addObdPid(0x0C, [this] { return encU16(m_rpm * 4.0); });
    s.addObdPid(0x0D, [this] { return encU8(rx(msg::AbsStatus, QStringLiteral("VehicleSpeed"))); });
    s.addObdPid(0x11, [this] { return encU8(m_throttlePct * 2.55); });
    s.addObdPid(0x1F, [this] { return encU16(static_cast<double>(m_runMs) / 1000.0); });
    s.addObdPid(0x2F, [this] { return encU8(fuelLevel() / m_ctx.vehicle.tankLitres() * 255.0); });
    s.addObdPid(0x42, [this] { return encU16(m_ctx.vehicle.batteryVoltage() * 1000.0); });
    s.addObdPid(0x5E, [this] { return encU16(m_ctx.vehicle.fuelRateLph() * 20.0); });

    // --- OBD-II Mode 09 ---
    s.addObdInfoType(0x02, [] { return QByteArray(kVin); });
    s.addObdInfoType(0x04, [] { return QByteArray("ECUSIM-ECM-0241").leftJustified(16, '\0'); });
    s.addObdInfoType(0x0A, [] { return QByteArray("ECM-EngineControl").leftJustified(20, '\0'); });

    // --- manufacturer specific data identifiers ---
    s.addDid(0x1001, [this] { return encU16(m_ctx.sensors.ect.voltage() * 1000.0); });
    s.addDid(0x1002, [this] { return encU16(m_ctx.sensors.tps.voltage() * 1000.0); });
    s.addDid(0x1003, [this] {
        return encU8((m_running ? 0x01 : 0x00) | (m_limp ? 0x02 : 0x00) | (m_mil ? 0x04 : 0x00));
    });
    if (ctx.sensors.eop.config().fitted) {
        s.addDid(0x1005, [this] { return encU8(m_oilBar / 0.05); });
        s.addDid(0x1006, [this] { return encU16(m_ctx.sensors.eop.voltage() * 1000.0); });
    }
    s.addDid(0x1007, [this] { return encU16(m_ctx.sensors.fls.voltage() * 1000.0); });
    {
        // Each charging input is readable only when the vehicle's circuit wires it.
        const auto &wired = ctx.vehicle.chargingSignals;
        const auto millivolts = [](double v) { return encU16(std::max(0.0, v) * 1000.0); };
        if (wired.eldWired)
            s.addDid(0x1030, [this, millivolts] { return millivolts(m_ctx.vehicle.chargingSignals.eldVolts()); });
        if (wired.altFWired)
            s.addDid(0x1031, [this, millivolts] { return millivolts(m_ctx.vehicle.chargingSignals.altF.value_or(0.0)); });
        if (wired.altLWired) {
            s.addDid(0x1032, [this, millivolts] { return millivolts(m_ctx.vehicle.chargingSignals.altL.value_or(0.0)); });
            s.addDid(0x1034, [this] { return encU8(m_chargeWarn ? 1 : 0); });
        }
        if (wired.altCWired)
            s.addDid(0x1033, [this, millivolts] { return millivolts(m_ctx.vehicle.chargingSignals.altC.value_or(0.0)); });
    }
    {
        // Wired sensor inputs: pin voltages, and the generic OBD values they feed.
        const auto pin = [this](const Sensor SensorSet::*member) {
            return [this, member] { return encU16(std::max(0.0, (m_ctx.sensors.*member).voltage()) * 1000.0); };
        };
        const auto &sn = ctx.sensors;
        if (sn.iat.config().wired) {
            s.addDid(0x1035, pin(&SensorSet::iat));
            s.addObdPid(0x0F, [this] { return encU8(m_iat + 40.0); });
        }
        if (sn.map.config().wired) {
            s.addDid(0x1036, pin(&SensorSet::map));
            s.addObdPid(0x0B, [this] { return encU8(m_mapKpa); });
        }
        if (sn.tpsB.config().wired) s.addDid(0x1037, pin(&SensorSet::tpsB));
        if (sn.ect2.config().wired) s.addDid(0x103C, pin(&SensorSet::ect2));
        if (sn.ckp.config().wired) s.addDid(0x103D, pin(&SensorSet::ckp));
        if (sn.cmpA.config().wired) s.addDid(0x1040, pin(&SensorSet::cmpA));
        if (sn.cmpB.config().wired) s.addDid(0x1041, pin(&SensorSet::cmpB));
        if (sn.ks.config().wired) s.addDid(0x1042, pin(&SensorSet::ks));
        const auto volts = [](const std::optional<double> &v) { return encU16(std::max(0.0, v.value_or(0.0)) * 1000.0); };
        if (power.etcsWired) {
            s.addDid(0x103E, [this, volts] { return volts(m_ctx.vehicle.pcmPower.etcsPower); });
            s.addDid(0x103F, [this, volts] { return volts(m_ctx.vehicle.pcmPower.driveA); });
            s.addDid(0x1045, [this] { return encU8((etcsRelayCommanded() ? 0x01 : 0x00) | (etcsShutDown() ? 0x02 : 0x00)); });
        }
        if (power.afHeaterWired) s.addDid(0x1043, [this, volts] { return volts(m_ctx.vehicle.pcmPower.afHeater); });
        if (power.ho2sHeaterWired) s.addDid(0x1044, [this, volts] { return volts(m_ctx.vehicle.pcmPower.ho2sHeater); });
        if (power.ignitionCoilsWired)
            s.addDid(0x1046, [this] {
                int bits = 0;
                for (int c = 0; c < 4; ++c)
                    bits |= ignitionCoilsCommanded() && m_ctx.vehicle.pcmPower.coilSupplied[static_cast<size_t>(c)] ? 1 << c : 0;
                return encU8(bits);
            });
        if (ctx.vehicle.oilSwitchWired) {
            s.addDid(0x103A, [this] { return encU16(std::max(0.0, m_ctx.vehicle.oilSwitchVolts.value_or(0.0)) * 1000.0); });
            s.addDid(0x103B, [this] { return encU8(m_oilSwitchClosed ? 1 : 0); });
        }
        if (sn.appA.config().wired) {
            s.addDid(0x1038, pin(&SensorSet::appA));
            s.addObdPid(0x49, [this] { return encU8(m_ctx.sensors.appA.voltage() / 5.0 * 255.0); });
        }
        if (sn.appB.config().wired) {
            s.addDid(0x1039, pin(&SensorSet::appB));
            s.addObdPid(0x4A, [this] { return encU8(m_ctx.sensors.appB.voltage() / 5.0 * 255.0); });
        }
    }
    s.addDid(0x1004, [this] {
        QByteArray a = encU8(m_throttleAdapted ? 1 : 0);
        a.append(encU16(m_learnedClosedVolts * 1000.0));
        return a;
    });

    // --- throttle adaptation: learns the closed position of a new throttle body ---
    DiagnosticServer::Routine adaptation;
    adaptation.start = [this](const QByteArray &option, QByteArray &status) -> quint8 {
        if (!option.isEmpty())
            return Nrc::IncorrectMessageLength;
        if (m_learn == Learn::Running)
            return Nrc::RequestSequenceError;
        // Ignition on, engine stopped, foot off the pedal, vehicle at rest.
        const bool moving = !rxTimedOut(msg::AbsStatus) && rx(msg::AbsStatus, QStringLiteral("VehicleSpeed")) > 1.0;
        if (m_running || m_rpm > 50.0 || m_ctx.driver.throttlePedal > 0.02 || moving
            || m_throttleOff || !m_pedalFeedbackUsable)
            return Nrc::ConditionsNotCorrect;
        m_learn = Learn::Running;
        m_learnStartMs = now();
        m_learnMaxError = 0.0;
        status = adaptationStatus();
        return 0;
    };
    adaptation.stop = [this](QByteArray &status) -> quint8 {
        if (m_learn != Learn::Running)
            return Nrc::RequestSequenceError;
        abortAdaptation();
        status = adaptationStatus();
        return 0;
    };
    adaptation.results = [this] { return adaptationStatus(); };
    s.addRoutine(kThrottleAdaptation, adaptation);

    // --- engine OBD pack: air flow, oxygen sensor, fuel trims, misfire ---
    m_obdPack = ctx.config.has(Equipment::EngineObd);
    if (m_obdPack) {
        d.define(dtcDef(P0101, 500, true, 2)); // 10 ms task: 5 s
        d.define(dtcDef(P0102, 100, true));
        d.define(dtcDef(P0103, 100, true));
        d.define(dtcDef(P0131, 50, true));     // 100 ms task: 5 s
        d.define(dtcDef(P0132, 20, true));
        d.define(dtcDef(P0134, 1, true));      // one 10 s window without switching
        d.define(dtcDef(P0171, 50, true, 2));
        d.define(dtcDef(P0172, 50, true, 2));
        d.define(dtcDef(P0300, 1, true));      // per 200-revolution window
        for (int c = 1; c <= 4; ++c)
            d.define(dtcDef(misfireDtc(c), 1, true));

        // SAE J1979: trims as (A - 128) * 100 / 128 %, MAF as (256 A + B) / 100 g/s.
        const auto trim = [](double t) { return encU8(t * 128.0 + 128.0); };
        s.addObdPid(0x06, [this, trim] { return trim(m_stft); });
        s.addObdPid(0x07, [this, trim] { return trim(m_ltft); });
        s.addObdPid(0x10, [this] { return encU16(m_mafGps * 100.0); });
        s.addObdPid(0x14, [this, trim] {
            QByteArray a = encU8(m_ctx.sensors.o2.voltage() / 0.005);
            a.append(m_closedLoop ? trim(m_stft) : QByteArray(1, static_cast<char>(0xFF))); // FF: not used for trim
            return a;
        });
        s.addDid(0x1010, [this] {
            QByteArray a;
            for (quint64 n : m_reportedMisfires)
                a.append(encU8(static_cast<double>(n)));
            return a;
        });
        s.addDid(0x1011, [this] { return encU16(m_ctx.sensors.maf.voltage() * 1000.0); });

        DiagnosticServer::Routine reset;
        reset.start = [this](const QByteArray &option, QByteArray &status) -> quint8 {
            if (!option.isEmpty())
                return Nrc::IncorrectMessageLength;
            m_ltft = 0.0;
            m_stft = 0.0;
            status = encU8(DiagnosticServer::RoutineCompleted);
            return 0;
        };
        s.addRoutine(kResetFuelTrims, reset);
    }
    if (m_obdPack)
        setSnapshotDids({0xF404, 0xF405, 0xF406, 0xF407, 0xF40C, 0xF40D, 0xF410, 0xF411, 0xF442});
    else
        setSnapshotDids({0xF404, 0xF405, 0xF40C, 0xF40D, 0xF411, 0xF442});

    every(10, [this] { task10ms(); });
    every(100, [this] { task100ms(); });
}

void Ecm::onWake()
{
    m_crashCut = false;
    m_running = false;
    m_noSignalMs = 1000;
    m_crankMs = 0;
    m_haveLastEct = false;
    m_lastCounter = -1;
    m_runMs = 0;
    m_haveFuel = false;
    m_prevRpm = 0.0;
    m_o2Dead = false;
    m_closedLoop = false;
    // Monitor windows start empty in every driving cycle: firings and O2 swings from the last
    // trip must not count towards this one.
    m_windowFirings = 0;
    m_windowMisfires = {};
    m_misfireBits = 0;
    m_o2WindowMs = 0;
    m_o2Min = 1.0;
    m_o2Max = 0.0;
}

void Ecm::onSleep()
{
    // Without supply the injectors and the throttle actuator are dead.
    if (m_learn == Learn::Running)
        abortAdaptation();
    m_ctx.vehicle.fuelEnable = false;
    m_ctx.vehicle.throttleCmd = 0.0;
    m_ctx.vehicle.mixtureControl = false;
    m_running = false;
    m_milFlash = false;
}

bool Ecm::etcsRelayCommanded() const
{
    return m_ctx.vehicle.pcmPower.etcsWired && m_ctx.driver.ignition != Ignition::Off && awake()
        && !powerFault() && awakeForMs() >= kEtcsCheckMs && !etcsShutDown();
}

double Ecm::etcsDriveLevel() const
{
    // The actuator holds the plate against its return springs even at idle (estimated 10 %).
    return etcsRelayCommanded() ? 0.1 + 0.9 * std::clamp(m_ctx.vehicle.throttleCmd, 0.0, 1.0) : 0.0;
}

bool Ecm::heatersCommanded() const
{
    // Simulation solves the circuit before ticking the ECU. Open the drivers during the
    // last 2 ms of each period so the 100 ms task sees the released terminal voltage.
    return m_ctx.driver.ignition != Ignition::Off && awake() && !powerFault()
        && m_running && awakeForMs() % 100 < 98;
}

bool Ecm::ignitionCoilsCommanded() const
{
    // The coils are pulsed from the crankshaft signal, while cranking and running.
    return m_ctx.vehicle.pcmPower.ignitionCoilsWired && m_ctx.driver.ignition != Ignition::Off && awake()
        && !powerFault() && m_noSignalMs < 100;
}

void Ecm::etcs10ms()
{
    // Electronic throttle power: at key-on the PCM checks that its throttle power input is dead
    // while the control relay is released (relay stuck on), then energises the relay and expects
    // battery voltage there (relay off). It checks motor current, compares drive and return current to detect chassis leakage,
    // and monitors available actuator power. A drive failure releases the relay until key-off.
    // The voltage/current limits, minimum drive for leakage detection and debounces are estimates.
    using namespace dtc;
    const auto &power = m_ctx.vehicle.pcmPower;
    if (!power.etcsWired) return;
    if (etcsShutDown()) {
        // Diagnostic clearing and ECU reset leave the ignition-cycle latch in effect.
        if (!dtcs().testFailed(m_etcsShutdownCode))
            dtcs().reportDebouncedFailure(m_etcsShutdownCode);
        return;
    }
    const double ig1 = power.etcsPower.value_or(0.0);
    const qint64 awakeMs = awakeForMs();
    if (awakeMs < kEtcsCheckMs) {
        if (awakeMs >= kEtcsCheckMs / 2) dtcs().report(m_etcsRelayOnCode, ig1 > 6.0);
        return;
    }
    const bool powered = ig1 >= 6.0;
    dtcs().report(m_etcsRelayOffCode, !powered);
    if (powered) {
        const double amps = power.driveA.value_or(0.0);
        const bool leakage = power.returnA && std::abs(amps - *power.returnA) > 0.04;
        const bool shorted = amps > 4.0 || leakage;
        dtcs().report(P2118, amps > 4.0 || (leakage && etcsDriveLevel() >= 0.25));
        dtcs().report(P2101, !shorted && (amps < 0.03 || !m_ctx.vehicle.throttleActuatorAvailable));
    }
    for (const auto code : {m_etcsRelayOffCode, P2118, P2101}) {
        if (dtcs().testFailed(code)) {
            m_etcsShutdownCode = code;
            break;
        }
    }
}

void Ecm::camSensors10ms()
{
    // CMP sensors A and B: pulses are expected whenever the crankshaft sensor sees the
    // engine turn. Their loss sets the code only; the PCM's run strategy without them is not modelled.
    using namespace dtc;
    const bool turning = (m_running || m_crankMs > 300) && m_rpm >= 50.0;
    const auto check = [&](const Sensor &s, quint32 code) {
        if (s.config().wired && turning) dtcs().report(code, s.value() < 25.0);
    };
    check(m_ctx.sensors.cmpA, P0340);
    check(m_ctx.sensors.cmpB, P0365);
}

void Ecm::ignitionCoils10ms()
{
    // A coil that draws no primary current while it is pulsed: its supply, ground or trigger wire is
    // open, the trigger is shorted, or the coil itself has failed. How the PCM recognises this is not
    // documented; the current check and its 0.2 s debounce are estimates. Fuelling is unchanged.
    const bool turning = (m_running || m_crankMs > 300) && m_rpm >= 50.0;
    if (!turning || !ignitionCoilsCommanded()) return;
    for (int c = 1; c <= 4; ++c)
        dtcs().report(dtc::ignitionCoilDtc(c), !m_ctx.vehicle.pcmPower.coilSupplied[static_cast<size_t>(c - 1)]);
}

void Ecm::powerOutputs100ms()
{
    using namespace dtc;
    // Knock sensor: checked at 3,000 rpm or more; no activity
    // at the input there is a circuit fault. The 5 s debounce is an estimate; no retard is modelled.
    const Sensor &ks = m_ctx.sensors.ks;
    if (ks.config().wired && m_running && m_rpm >= 3000.0) dtcs().report(P0325, ks.value() < 0.5);
    // Heater drivers (A/F sensor, secondary HO2S): low-side outputs. Switched on, heater
    // current must flow. The periodic off sample detects a ground path bypassing the driver:
    // with the switch open, a healthy terminal is pulled up through the heater.
    const auto &power = m_ctx.vehicle.pcmPower;
    const auto heater = [&](bool wired, quint32 code, const std::optional<double> &driver, bool supplied) {
        if (wired) dtcs().report(code, driver.value_or(0.0) < 6.0 || (m_running && !supplied));
    };
    heater(power.afHeaterWired, P0135, power.afHeater, power.afHeaterSupplied);
    heater(power.ho2sHeaterWired, P0141, power.ho2sHeater, power.ho2sHeaterSupplied);
}

std::optional<int> Ecm::measuredGear() const
{
    const Sensor &sensor = m_ctx.sensors.gearPos;
    if (!sensor.config().fitted || sensor.voltage() < 0.2 || sensor.voltage() > 4.8)
        return std::nullopt;
    return std::clamp(static_cast<int>(std::lround(sensor.value())), -1, 6);
}

void Ecm::riderInterlocks10ms()
{
    // Each switch is read through a 0.5 / 4.5 V window: outside it the circuit is faulty and
    // the input counts as "unsafe", so a broken wire never lets the engine run in gear.
    using namespace dtc;
    auto &sensors = m_ctx.sensors;
    const auto bad = [](const Sensor &s) { return s.voltage() < 0.2 || s.voltage() > 4.8; };
    const auto active = [&](const Sensor &s) { return !bad(s) && s.value() > 0.5; };
    const auto released = [&](const Sensor &s) { return !bad(s) && s.value() < 0.5; };
    dtcs().report(P1601, bad(sensors.stand));
    dtcs().report(P1602, bad(sensors.clutchSwitch));
    dtcs().report(P1603, bad(sensors.stopSwitch));
    dtcs().report(P1604, bad(sensors.tilt));
    const bool neutral = measuredGear() == 0; // an unknown gear never counts as neutral
    const bool standUp = released(sensors.stand);
    VehicleModel &v = m_ctx.vehicle;
    // Run: switch in RUN, upright, and the stand up unless the gearbox is in neutral.
    v.runAllowed = released(sensors.stopSwitch) && released(sensors.tilt) && (neutral || standUp);
    // Start: in neutral, or in gear with the stand up and the clutch lever pulled.
    v.starterAllowed = neutral || (standUp && active(sensors.clutchSwitch));
}

void Ecm::mixtureControl10ms()
{
    using namespace dtc;
    auto &v = m_ctx.vehicle;
    const Sensor &maf = m_ctx.sensors.maf;

    // --- air: the meter, checked against a speed-density model from rpm and throttle ---------
    const bool mafLow = rangeLow(maf);
    const bool mafHigh = rangeHigh(maf);
    dtcs().report(P0102, mafLow);
    dtcs().report(P0103, mafHigh);
    const double modelled = m_ctx.vehicle.expectedAirGps(m_rpm, m_throttlePct / 100.0);
    const double measured = maf.value();
    if (m_running && m_runMs > 5000 && m_coolant > 60.0 && !mafLow && !mafHigh)
        dtcs().report(P0101, std::abs(measured - modelled) > 0.3 * std::max(modelled, 2.0));
    m_mafOk = !mafLow && !mafHigh && !dtcs().testFailed(P0101) && !dtcs().testFailed(P0102)
        && !dtcs().testFailed(P0103);
    m_mafGps = m_mafOk ? measured : modelled; // substitute: speed-density

    // --- closed loop: a P-jump at every switch of the sensor, then a slow ramp -----------------
    const double o2Volts = m_ctx.sensors.o2.voltage();
    const bool fuelCut = v.fuelRateLph() <= 0.0;
    // The heated sensor is ready 3 s after the start. If it then sits around the 0.45 V bias for
    // 3 s although the loop drives the mixture, it is dead or disconnected: back to open loop
    // instead of chasing it, until it moves again.
    if (o2Volts > 0.55 || o2Volts < 0.35) {
        m_o2ActiveMs = now();
        m_o2Dead = false;
    }
    if (m_closedLoop && now() - m_o2ActiveMs > 3000)
        m_o2Dead = true;
    const bool wasClosed = m_closedLoop;
    m_closedLoop = m_running && m_runMs > 3000 && m_coolant > 40.0 && m_o2Ok && !m_o2Dead && !fuelCut;
    if (m_closedLoop && !wasClosed)
        m_o2ActiveMs = now(); // give the loop time to make the sensor switch
    if (m_closedLoop) {
        const int side = o2Volts > 0.45 ? 1 : -1; // rich : lean
        if (m_o2Side != 0 && side != m_o2Side)
            m_stft -= side * 0.03; // P-jump at every switch
        m_stft -= side * 0.0004;   // then 4 %/s towards the other side
        m_o2Side = side;
        m_stft = std::clamp(m_stft, -kTrimLimit, kTrimLimit);
    } else if (!fuelCut) {
        m_stft = 0.0; // open loop: the learned value alone
        m_o2Side = 0;
    }
    v.mixtureControl = true;
    v.fuelMassGps = m_mafGps / 14.7 * (1.0 + m_stft + m_ltft);
}

void Ecm::obdMonitors100ms()
{
    using namespace dtc;
    auto &v = m_ctx.vehicle;

    // --- long-term adaptation: moves a persistent short-term correction into the learned value ---
    // Only while the sensor really switches: a stuck sensor must not teach the adaptation.
    if (m_closedLoop && now() - m_o2ActiveMs < 1000 && std::abs(m_stft) > 0.02) {
        const double move = m_stft * 0.04;
        m_ltft = std::clamp(m_ltft + move, -kTrimLimit, kTrimLimit);
        m_stft -= move;
    }

    // --- oxygen sensor ---------------------------------------------------------------------------
    const double o2Volts = m_ctx.sensors.o2.voltage();
    const bool o2Expected = m_running && m_runMs > 3000 && m_coolant > 40.0 && v.fuelRateLph() > 0.0;
    dtcs().report(P0132, o2Volts > 1.2);
    if (o2Expected) {
        dtcs().report(P0131, o2Volts < 0.04);
        m_o2Min = std::min(m_o2Min, o2Volts);
        m_o2Max = std::max(m_o2Max, o2Volts);
        m_o2WindowMs += 100;
        if (m_o2WindowMs >= 10000) {
            dtcs().report(P0134, m_o2Max < 0.6 && m_o2Min > 0.3);
            m_o2Min = 1.0;
            m_o2Max = 0.0;
            m_o2WindowMs = 0;
        }
    }
    m_o2Ok = o2Volts <= 1.2 && !dtcs().testFailed(P0131) && !dtcs().testFailed(P0132) && !dtcs().testFailed(P0134);

    // --- mixture: trims at the limit mean the engine gets air or fuel the ECM does not know about ---
    if (m_closedLoop && m_runMs > 8000) {
        const double total = m_stft + m_ltft;
        dtcs().report(P0171, total > 0.23);
        dtcs().report(P0172, total < -0.23);
    }

    // --- misfire: counted per cylinder over 200 revolutions (400 firings) ----------------------------
    const quint64 firings = v.firingEvents();
    const bool crankOk = m_ctx.sensors.ckp.circuit() == CircuitState::Ok;
    if (m_running && crankOk && m_runMs > 1000) {
        m_windowFirings += firings - m_lastFirings;
        for (int c = 0; c < 4; ++c)
            m_windowMisfires[static_cast<size_t>(c)] += v.misfires(c + 1) - m_lastMisfires[static_cast<size_t>(c)];
    }
    m_lastFirings = firings;
    for (int c = 0; c < 4; ++c)
        m_lastMisfires[static_cast<size_t>(c)] = v.misfires(c + 1);
    if (m_windowFirings >= 400) {
        int cylinders = 0;
        quint64 total = 0;
        quint8 bits = 0;
        for (int c = 0; c < 4; ++c) {
            const quint64 n = m_windowMisfires[static_cast<size_t>(c)];
            const bool bad = static_cast<double>(n) / (static_cast<double>(m_windowFirings) / 4.0) > 0.05;
            dtcs().report(misfireDtc(c + 1), bad);
            cylinders += bad ? 1 : 0;
            bits |= bad ? static_cast<quint8>(1u << c) : 0;
            total += n;
            m_reportedMisfires[static_cast<size_t>(c)] = n;
        }
        dtcs().report(P0300, cylinders > 1);
        // Above 8 % of all firings the unburned fuel overheats the catalyst: the MIL flashes.
        m_milFlash = static_cast<double>(total) / static_cast<double>(m_windowFirings) > 0.08;
        m_misfireBits = bits;
        m_windowFirings = 0;
        m_windowMisfires = {};
    }
    if (!m_running)
        m_milFlash = false;
}

QByteArray Ecm::adaptationStatus() const
{
    QByteArray a = encU8(static_cast<int>(m_learn));
    a.append(encU16(m_learnedClosedVolts * 1000.0));
    return a;
}

void Ecm::abortAdaptation()
{
    m_learn = Learn::Aborted;
    m_ctx.vehicle.throttleCmd = 0.0;
}

void Ecm::runAdaptation(double pedal)
{
    auto &v = m_ctx.vehicle;
    const Sensor &tps = m_ctx.sensors.tps;
    // Somebody pressed the pedal or turned the key to start: the learn is invalid.
    if (pedal > 0.05 || v.starterEngaged() || m_running) {
        abortAdaptation();
        return;
    }
    const qint64 t = now() - m_learnStartMs;
    // Open fully in 1 s, close again in 1 s, then rest closed and measure the stop.
    const double cmd = t < 1000 ? t / 1000.0 : (t < 2000 ? 1.0 - (t - 1000) / 1000.0 : 0.0);
    v.throttleCmd = cmd;
    // The sensor must follow the plate (the motor needs ~50 ms, hence the tolerance).
    if (t > 100)
        m_learnMaxError = std::max(m_learnMaxError, std::abs(tps.value() - cmd * 100.0));
    if (t < kAdaptationMs)
        return;

    v.throttleCmd = 0.0;
    const double closed = tps.voltage();
    const bool ok = m_learnMaxError <= 15.0 && closed > 0.2 && closed < 1.0;
    m_learn = ok ? Learn::Completed : Learn::Failed;
    if (ok) {
        m_learnedClosedVolts = closed;
        if (!m_throttleAdapted) {
            m_throttleAdapted = true;
            if (onConfigured)
                onConfigured(QStringLiteral("throttle_body"));
        }
    }
}

void Ecm::onMessage(quint32 id, const QCanBusFrame &frame)
{
    if (id != msg::AbsWheelSpeeds || !monitoringEnabled())
        return;
    // End-to-end check: the CRC covers bytes 0..6, the alive counter must move on.
    const QByteArray p = frame.payload();
    if (p.size() < 8)
        return;
    const bool crcOk = crc8J1850(p.left(7)) == static_cast<quint8>(p[7]);
    const int counter = (static_cast<quint8>(p[6]) >> 4) & 0x0F;
    dtcs().report(dtc::U0415Checksum, !crcOk);
    if (m_lastCounter >= 0)
        dtcs().report(dtc::U0415Counter, counter == m_lastCounter);
    m_lastCounter = counter;
}

void Ecm::task10ms()
{
    using namespace dtc;
    auto &v = m_ctx.vehicle;
    auto &sensors = m_ctx.sensors;
    const DriverInputs &driver = m_ctx.driver;

    // --- crankshaft sensor / engine state -----------------------------------
    m_rpm = sensors.ckp.value();
    const bool noSignal = m_rpm < 50.0;
    // A stalling engine runs down through the low speeds; a broken sensor drops to zero at once.
    // Only the second one is a crankshaft sensor fault.
    if (m_running && noSignal && m_prevRpm < 400.0) {
        m_running = false;
        m_noSignalMs = 1000;
    }
    if (!noSignal)
        m_prevRpm = m_rpm; // last engine speed seen with a signal
    // The ECM drives the starter relay, so it knows whether the engine is really being cranked
    // (the starter is inhibited outside P/N and with a flat battery).
    const bool cranking = v.starterEngaged() && !m_running;
    m_crankMs = cranking ? m_crankMs + 10 : 0;
    // The engine must be turning while it runs or while the starter has had time to spin it.
    if (m_running || m_crankMs > 300)
        dtcs().report(P0335, noSignal);
    m_noSignalMs = noSignal ? std::min(m_noSignalMs + 10, 1000) : 0;
    if (m_running && m_noSignalMs >= 200)
        m_running = false;
    else if (!m_running && m_rpm > 400.0) {
        m_running = true;
        m_runMs = 0; // PID 0x1F counts from engine start
    }
    // No crank signal -> no injection/ignition timing -> the engine cannot run.
    // After an airbag deployment the fuel pump stays off until the key is turned off.
    if (receivedSince(msg::SrsStatus, now() - awakeForMs()) && !rxTimedOut(msg::SrsStatus)
        && rx(msg::SrsStatus, QStringLiteral("CrashDetected")) > 0.5)
        m_crashCut = true;
    v.fuelEnable = m_noSignalMs < 100 && !m_crashCut;
    if (m_running)
        m_runMs += 10;
    camSensors10ms();
    ignitionCoils10ms();

    // --- throttle -------------------------------------------------------------
    const bool tpsLow = rangeLow(sensors.tps);
    const bool tpsHigh = rangeHigh(sensors.tps);
    dtcs().report(P0122, tpsLow);
    dtcs().report(P0123, tpsHigh);
    const double commandedPct = v.throttleCmd * 100.0;
    if (m_running && !tpsLow && !tpsHigh)
        dtcs().report(P0121, std::abs(sensors.tps.value() - commandedPct) > 20.0);
    const bool tpsFault = tpsLow || tpsHigh || dtcs().testFailed(P0121) || dtcs().testFailed(P0122)
        || dtcs().testFailed(P0123);
    // A wired second track (throttle position sensor B): either track keeps the throttle controllable in
    // limp mode; with both lost, or the two disagreeing, the throttle control is switched off.
    // Which reactions the PCM applies is not documented; these are simulator estimates.
    const Sensor &tpsB = sensors.tpsB;
    bool tpsBFault = false;
    m_throttleOff = false;
    if (tpsB.config().wired) {
        const bool low = rangeLow(tpsB), high = rangeHigh(tpsB);
        dtcs().report(P0222, low);
        dtcs().report(P0223, high);
        // Agreement at the forced closed position cannot prove the fault has cleared.
        if (m_throttleCorrelationLatched || (!tpsLow && !tpsHigh && !low && !high))
            dtcs().report(P2135, m_throttleCorrelationLatched
                || std::abs(sensors.tps.unclampedValue() - tpsB.unclampedValue()) > 10.0);
        m_throttleCorrelationLatched = m_throttleCorrelationLatched || dtcs().testFailed(P2135);
        tpsBFault = low || high || dtcs().testFailed(P0222) || dtcs().testFailed(P0223);
        m_throttleOff = (tpsFault && tpsBFault) || m_throttleCorrelationLatched;
    }

    // --- accelerator pedal: the driver's request, from its sensors where they are wired --------
    double pedal = std::clamp(driver.throttlePedal, 0.0, 1.0);
    bool pedalLimp = false;
    m_pedalFeedbackUsable = true;
    const Sensor &appA = sensors.appA, &appB = sensors.appB;
    if (appA.config().wired || appB.config().wired) {
        const auto track = [this](const Sensor &s, quint32 lowCode, quint32 highCode) {
            if (!s.config().wired) return false;
            const bool low = rangeLow(s), high = rangeHigh(s);
            dtcs().report(lowCode, low);
            dtcs().report(highCode, high);
            return !low && !high && !dtcs().testFailed(lowCode) && !dtcs().testFailed(highCode);
        };
        const bool aOk = track(appA, P2122, P2123), bOk = track(appB, P2127, P2128);
        if (aOk && bOk)
            dtcs().report(P2138, std::abs(appA.unclampedValue() - appB.unclampedValue()) > 10.0);
        const bool disagree = appA.config().wired && appB.config().wired && dtcs().testFailed(P2138);
        // One good track, or two that disagree (take the lower), drive in limp mode; with no
        // usable track the request is ignored (idle). Simulator estimates, as above.
        if (aOk && bOk && !disagree) pedal = appA.value() / 100.0;
        else if (aOk && bOk) pedal = std::min(appA.value(), appB.value()) / 100.0;
        else if (aOk || bOk) pedal = (aOk ? appA : appB).value() / 100.0;
        else pedal = 0.0;
        pedal = std::clamp(pedal, 0.0, 1.0);
        pedalLimp = (appA.config().wired && !aOk) || (appB.config().wired && !bOk) || disagree;
        m_pedalFeedbackUsable = (aOk || bOk) && !disagree;
    }
    m_pedal = pedal;

    // Limp home: without a trustworthy throttle feedback the opening is limited.
    // A throttle body whose closed position is unknown cannot be trusted at idle either.
    // With the ETCS shut down the actuator is unpowered: the plate rests at its default position.
    dtcs().report(P2176, !m_throttleAdapted);
    etcs10ms();
    m_limp = m_throttleOff || etcsShutDown() || tpsFault || tpsBFault || pedalLimp || !m_throttleAdapted;
    if (m_learn == Learn::Running) {
        if (m_throttleOff || etcsShutDown() || !m_pedalFeedbackUsable)
            abortAdaptation();
        else
            runAdaptation(std::max(pedal, driver.throttlePedal));
    } else {
        v.throttleCmd = m_throttleOff || etcsShutDown() ? 0.0 : m_limp ? std::min(pedal, 0.25) : pedal;
    }
    // Stability control asks for less torque while it fights an understeering car.
    if (!rxTimedOut(msg::AbsChassis) && rx(msg::AbsChassis, QStringLiteral("EscActive")) > 0.5)
        v.throttleCmd = std::min(v.throttleCmd, 0.1);
    m_throttlePct = !tpsFault ? sensors.tps.value()
        : tpsB.config().wired && !tpsBFault ? tpsB.value() : v.throttleCmd * 100.0;
    if (m_obdPack)
        mixtureControl10ms();

    send(msg::EcmEngine, {{QStringLiteral("EngineRPM"), m_rpm},
                             {QStringLiteral("ThrottlePos"), m_throttlePct},
                             {QStringLiteral("PedalPos"), pedal * 100.0},
                             {QStringLiteral("EngineTorque"), v.engineTorque()}});
}

void Ecm::task100ms()
{
    using namespace dtc;
    auto &sensors = m_ctx.sensors;

    // --- coolant temperature ----------------------------------------------
    const bool high = rangeHigh(sensors.ect); // open circuit: the pull-up wins
    const bool low = rangeLow(sensors.ect);   // short to ground
    dtcs().report(P0118, high);
    dtcs().report(P0117, low);
    const double raw = sensors.ect.value();
    if (!high && !low) {
        bool implausible = m_haveLastEct && std::abs(raw - m_lastEct) > 10.0;
        if (!m_haveLastEct)
            m_startEct = raw;
        // A cold engine must warm up: a sensor that has not moved after 90 s is stuck.
        if (m_runMs > 90'000 && m_startEct < 50.0 && std::abs(raw - m_startEct) < 3.0)
            implausible = true;
        dtcs().report(P0116, implausible);
        m_lastEct = raw;
        m_haveLastEct = true;
    } else {
        m_haveLastEct = false;
    }
    const bool ectFault = high || low || dtcs().testFailed(P0116) || dtcs().testFailed(P0117)
        || dtcs().testFailed(P0118);
    m_coolant = ectFault ? 80.0 : raw; // substitute value keeps the engine driveable
    dtcs().report(P0217, m_coolant > 118.0);
    m_coolantWarn = m_coolant > 112.0;

    // --- intake air temperature and manifold pressure (wired sensor inputs) ----
    if (sensors.iat.config().wired) {
        const bool iatLow = rangeLow(sensors.iat), iatHigh = rangeHigh(sensors.iat);
        dtcs().report(P0112, iatLow);
        dtcs().report(P0113, iatHigh);
        const bool fault = iatLow || iatHigh || dtcs().testFailed(P0112) || dtcs().testFailed(P0113);
        m_iat = fault ? 20.0 : sensors.iat.value(); // substitute: a mild intake temperature
    }
    if (sensors.map.config().wired) {
        const bool mapLow = rangeLow(sensors.map), mapHigh = rangeHigh(sensors.map);
        dtcs().report(P0107, mapLow);
        dtcs().report(P0108, mapHigh);
        const bool fault = mapLow || mapHigh || dtcs().testFailed(P0107) || dtcs().testFailed(P0108);
        m_mapKpa = fault ? VehicleModel::kBarometricKpa : sensors.map.value();
    }

    // --- supply voltage and TCM lamp request --------------------------------
    if (m_running)
        dtcs().report(P0562, m_ctx.vehicle.batteryVoltage() < 11.0);
    // Charging inputs: the regulator pulls L low while it is not generating, so the engine
    // controller requests the charge lamp; the load detector output falls with electrical load.
    const auto &charging = m_ctx.vehicle.chargingSignals;
    if (charging.altLWired)
        m_chargeWarn = !charging.altL || *charging.altL < 2.0;
    if (charging.eldWired) {
        // Outside its 0.1-4.8 V working range: estimated thresholds and a 3 s debounce.
        dtcs().report(m_eldLowCode, charging.eldVolts() < 0.08);
        dtcs().report(m_eldHighCode, charging.eldVolts() > 4.92);
    }
    if (monitoringEnabled() && !rxTimedOut(msg::TcmStatus))
        dtcs().report(P0700, rx(msg::TcmStatus, QStringLiteral("TcmMilReq")) > 0.5);

    // --- fuel level sender ------------------------------------------------------
    const double fuelVolts = sensors.fls.voltage();
    const bool flsHigh = fuelVolts > 4.8; // open circuit: the pull-up wins, reads empty
    const bool flsLow = fuelVolts < 0.2;  // short to ground, reads full
    dtcs().report(P0463, flsHigh);
    dtcs().report(P0462, flsLow);
    m_fuelValid = !flsHigh && !flsLow && !dtcs().testFailed(P0462) && !dtcs().testFailed(P0463);
    // Damped against fuel sloshing in the tank (time constant 3 s). While the circuit is faulty
    // the last good level is kept, so a repaired sender does not start from zero.
    if (!flsHigh && !flsLow) {
        const double rawFuel = sensors.fls.value();
        m_fuelL = m_haveFuel ? m_fuelL + (rawFuel - m_fuelL) * 0.1 / 3.0 : rawFuel;
        m_haveFuel = true;
    }

    // --- coolant temperature sensor 2 (radiator outlet, wired sensor input) ------
    if (sensors.ect2.config().wired) {
        const bool ect2Low = rangeLow(sensors.ect2), ect2High = rangeHigh(sensors.ect2);
        dtcs().report(P2184, ect2Low);
        dtcs().report(P2185, ect2High);
        const bool fault = ect2Low || ect2High || dtcs().testFailed(P2184) || dtcs().testFailed(P2185);
        m_ect2 = fault ? m_coolant : sensors.ect2.value();
    }

    // --- oil pressure -------------------------------------------------------------
    if (m_ctx.vehicle.oilSwitchWired) {
        // A wired oil pressure switch grounds the PCM's 12 V pull-up when the pressure is lost (about 0 V
        // with the ignition ON, battery voltage running). The PCM requests the lamp over CAN; an
        // open input therefore hides the key-on lamp, a grounded one keeps it on. No pressure value.
        m_oilSwitchClosed = m_ctx.vehicle.oilSwitchVolts.value_or(0.0) < 6.0;
        m_oilBar = 0.0;
        m_oilWarn = m_oilSwitchClosed;
    } else {
        const double oilVolts = sensors.eop.voltage();
        const bool eopLow = oilVolts < 0.2;
        const bool eopHigh = oilVolts > 4.8;
        dtcs().report(P0522, eopLow);
        dtcs().report(P0523, eopHigh);
        const bool eopOk = !eopLow && !eopHigh && !dtcs().testFailed(P0522) && !dtcs().testFailed(P0523);
        m_oilBar = eopOk ? sensors.eop.value() : 0.0;
        if (m_running && m_runMs > 3000 && eopOk)
            dtcs().report(P0524, m_oilBar < 0.4);
        // The lamp is lit with the engine stopped (no pressure) and, fail-safe, with a sensor fault.
        m_oilWarn = !eopOk || m_oilBar < 0.4;
    }

    powerOutputs100ms();
    if (m_obdPack)
        obdMonitors100ms();

    m_mil = dtcs().milRequested();

    send(msg::EcmStatus, {{QStringLiteral("CoolantTemp"), m_coolant},
                             {QStringLiteral("MilReq"), m_mil ? 1 : 0},
                             {QStringLiteral("CoolantWarnReq"), m_coolantWarn ? 1 : 0},
                             {QStringLiteral("EngineRunning"), m_running ? 1 : 0},
                             {QStringLiteral("EngineLimp"), m_limp ? 1 : 0},
                             {QStringLiteral("MilFlash"), m_milFlash ? 1 : 0},
                             {QStringLiteral("ChargeWarnValid"), m_ctx.vehicle.chargingSignals.altLWired ? 1 : 0},
                             {QStringLiteral("ChargeWarnReq"), m_chargeWarn ? 1 : 0}});
    if (m_obdPack)
        send(msg::EcmMixture, {{QStringLiteral("AirMassFlow"), m_mafGps},
                                  {QStringLiteral("O2Voltage"), sensors.o2.voltage()},
                                  {QStringLiteral("ShortTermFuelTrim"), m_stft * 100.0},
                                  {QStringLiteral("LongTermFuelTrim"), m_ltft * 100.0},
                                  {QStringLiteral("ClosedLoop"), m_closedLoop ? 1 : 0},
                                  {QStringLiteral("MisfireCyl"), m_misfireBits}});
    send(msg::EcmFuel, {{QStringLiteral("FuelLevel"), fuelLevel()},
                           {QStringLiteral("FuelLevelExtended"), m_ctx.vehicle.tankLitres() > 63.75 ? fuelLevel() : 0.0},
                           {QStringLiteral("FuelLevelValid"), m_fuelValid ? 1 : 0},
                           {QStringLiteral("OilPressureWarn"), m_oilWarn ? 1 : 0},
                           {QStringLiteral("FuelRate"), m_ctx.vehicle.fuelRateLph()},
                           {QStringLiteral("OilPressure"), m_oilBar}});
}

} // namespace ecusim
