#include "sim/Simulation.h"

#include "sim/ScenarioRunner.h"
#include "vehicle/VehicleProfile.h"
#include <cmath>

#include <algorithm>

namespace ecusim {

Simulation::Simulation(const VehicleConfig &config)
    : m_config(config), m_vehicle(config),
      m_electrical(config.profile() ? config.profile()->document.value("electrical").toObject() : QJsonObject())
{
    if (!m_dbc.loadFile(QStringLiteral(":/ecusim/dbc/vehicle.dbc")))
        m_error = QStringLiteral("CAN database: ") + m_dbc.errorString();

    m_sensors.fitEngineObd(m_config.has(Equipment::EngineObd));
    m_sensors.fitEsc(m_config.has(Equipment::Esc));
    m_sensors.fitKind(m_config.kind());
    m_sensors.fitParameters(m_config.parameters());
    // Sensors the vehicle circuit wires are read through it (decided before the ECUs exist).
    m_sensors.fitCircuit(m_electrical.definition().value(QStringLiteral("sensors")).toObject());
    if (m_config.manual())
        m_driver.selector = Selector::N; // the selector mirrors the manual gear: neutral
    if (m_electrical.internalBattery())
        m_battery.emplace(m_electrical.batteryCapacityAh(), m_electrical.batteryInitialSoc());
    // Controllers decide at construction which inputs they monitor.
    const auto wired = m_electrical.definition().value(QStringLiteral("signals")).toObject();
    m_vehicle.chargingSignals.eldWired = wired.contains(QStringLiteral("eld"));
    m_vehicle.chargingSignals.altLWired = wired.contains(QStringLiteral("alt_l"));
    m_vehicle.chargingSignals.altFWired = wired.contains(QStringLiteral("alt_f"));
    m_vehicle.chargingSignals.altCWired = wired.contains(QStringLiteral("alt_c"));
    // A wired oil pressure switch replaces the generic oil pressure sensor.
    m_vehicle.oilSwitchWired = wired.contains(QStringLiteral("oil_pressure"));
    if (m_vehicle.oilSwitchWired) m_sensors.fitOilPressureSensor(false);
    // Electronic throttle power and exhaust sensor heaters: each enables only its own monitoring.
    m_vehicle.pcmPower.etcsWired = wired.contains(QStringLiteral("etcs_power"));
    m_vehicle.pcmPower.afHeaterWired = wired.contains(QStringLiteral("af_heater"));
    m_vehicle.pcmPower.ho2sHeaterWired = wired.contains(QStringLiteral("ho2s_heater"));
    m_vehicle.pcmPower.ignitionCoilsWired = m_electrical.hasConsumer(QStringLiteral("ignition_coil_1"));
    m_ctx = std::make_unique<SimContext>(SimContext{m_bus, m_dbc, m_vehicle, m_driver, m_sensors, m_config, m_electrical});
    m_abs = std::make_unique<AbsEcu>(*m_ctx);
    m_ecm = std::make_unique<Ecm>(*m_ctx);
    if (m_config.kind() == VehicleKind::AutomaticCar)
        m_tcm = std::make_unique<Tcm>(*m_ctx); // manual gearboxes report through the ECM
    m_bcm = std::make_unique<Bcm>(*m_ctx);
    m_ipc = std::make_unique<Ipc>(*m_ctx);
    if (m_config.has(Equipment::Srs))
        m_srs = std::make_unique<Srs>(*m_ctx);
    m_tester = std::make_unique<DiagnosticTester>(m_bus);
    m_replayer = std::make_unique<TraceReplayer>(m_bus);
    m_scenario = std::make_unique<ScenarioRunner>(*this);

    m_bus.addListener([this](const BusFrame &frame) {
        m_trace.record(frame);
        if (DiagId::isDiagnostic(frame.frame.frameId()))
            return;
        const QVariantMap values = m_dbc.decode(frame.frame);
        for (auto it = values.cbegin(); it != values.cend(); ++it) {
            m_signals.insert(it.key(), it.value().toDouble());
            m_signalTimeUs.insert(it.key(), frame.timeUs);
        }
    });

    // The scan tool configured a replaced part (coding written, adaptation learned): the
    // "unconfigured" fault is over without a repair.
    for (Ecu *e : ecus())
        e->onConfigured = [this](const QString &targetId) {
            for (qsizetype i = 0; i < m_activeFaults.size(); ++i)
                if (m_activeFaults.at(i).targetId == targetId
                    && m_activeFaults.at(i).fault.type == FaultType::Unconfigured) {
                    m_activeFaults.removeAt(i);
                    return;
                }
        };

    buildFaultTargets();
    updateElectrical();
}

Simulation::~Simulation() = default;

QList<Ecu *> Simulation::ecus() const
{
    // Diagnosable units in address order, the cluster last.
    QList<Ecu *> list{m_ecm.get()};
    if (m_tcm) list.append(m_tcm.get());
    list << m_abs.get() << m_bcm.get();
    if (m_srs)
        list.append(m_srs.get());
    list.append(m_ipc.get());
    return list;
}

Ecu *Simulation::ecu(const QString &name) const
{
    for (Ecu *e : ecus())
        if (e->identity().name.compare(name, Qt::CaseInsensitive) == 0)
            return e;
    return nullptr;
}

void Simulation::requestEngineStart()
{
    if (m_driver.ignition == Ignition::Off)
        m_driver.ignition = Ignition::On;
    m_startRequestUntilMs = nowMs() + 3000;
}

void Simulation::step()
{
    const qint64 ms = nowMs();

    if (m_driver.selector == Selector::R && m_vehicle.params().reverseRatio <= 0.0)
        m_driver.selector = Selector::N;

    if (m_startRequestUntilMs >= 0) {
        const bool done = m_vehicle.engineRunning() || ms >= m_startRequestUntilMs
            || m_driver.ignition == Ignition::Off;
        if (done) {
            m_startRequestUntilMs = -1;
            if (m_driver.ignition == Ignition::Start)
                m_driver.ignition = Ignition::On;
        } else {
            m_driver.ignition = Ignition::Start;
        }
    }

    if (m_driver.ignition == Ignition::Off)
        m_ecm->ignitionOff();
    updateElectrical();
    m_vehicle.step(static_cast<double>(kStepUs) / 1e6, m_driver);
    m_sensors.update(m_vehicle, m_driver, ms);
    updateCircuitSensors();
    for (Ecu *e : ecus())
        e->tick(ms);
    m_tester->tick(ms);
    m_replayer->tick(m_timeUs);
    m_bus.tick(m_timeUs, kStepUs);
    m_scenario->tick(ms);

    m_timeUs += kStepUs;
}

void Simulation::updateElectrical()
{
    if (!m_electrical.fitted()) return;
    const bool ignition = m_driver.ignition != Ignition::Off;
    if (ignition && !m_electricalIgnition) m_primeUntilMs = nowMs() + m_electrical.primeMs();
    if (!ignition) m_primeUntilMs = -1;
    m_electricalIgnition = ignition;
    // Timing is documented; residual pressure and the pickup thresholds remain approximations.
    // A loss of the common PCM supply disables both existing logical training controllers.
    const auto &ckp = m_sensors.ckp;
    const bool crankSignal = ckp.circuit() == CircuitState::Ok && ckp.value() > 50.0;
    const bool pump = ignition && (nowMs() < m_primeUntilMs || crankSignal)
        && !m_ecm->powerFault() && m_ecm->fuelPumpPermitted() && m_vehicle.runAllowed;
    // Integrate the preceding interval before solving the circuit at the new state of charge.
    if (m_battery)
        m_battery->step(static_cast<double>(kStepUs) / 1e6, m_electrical.batteryCurrentA().value_or(0.0));
    // With a battery model the circuit sees its EMF and returns the terminal voltage under load;
    // otherwise the plant's generic voltage is an ideal reference.
    const double source = m_battery ? m_battery->emf() : m_vehicle.batteryVoltage();
    // The PCM's own outputs: the ETCS relay and actuator drive, the exhaust sensor heaters and the
    // ignition coil pulses.
    const bool etcs = m_ecm->etcsRelayCommanded(), heaters = m_ecm->heatersCommanded();
    const bool coils = m_ecm->ignitionCoilsCommanded();
    m_electrical.setLevels({{"throttle_drive", m_ecm->etcsDriveLevel()}});
    const bool bcmPowered = !m_bcm->powerFault();
    const bool batteryDepleted = m_battery && m_battery->depleted();
    m_electrical.step(nowMs(), source, {{"ignition", ignition},
        {"etcs_relay", etcs}, {"throttle_drive", etcs}, {"af_heater", heaters}, {"ho2s_heater", heaters},
        {"ignition_coils", coils},
        {"start", m_driver.ignition == Ignition::Start}, // ST stays live while the key is held
        {"park_neutral", m_driver.selector == Selector::P || m_driver.selector == Selector::N}, {"pump", pump},
        {"alternator", m_vehicle.engineRunning() && !m_vehicle.alternatorFailed},
        {"parking", bcmPowered && m_bcm->parkLampsOn()}, {"low_beam", bcmPowered && m_bcm->lowBeamOn()},
        {"high_beam", bcmPowered && m_bcm->highBeamOn()},
        // The oil pressure switch closes below an estimated 0.3 bar (30 kPa).
        {"oil_pressure_low", m_vehicle.oilPressureBar() < 0.3}}, batteryDepleted);
    if (m_battery)
        m_vehicle.circuitBatteryVoltage = m_electrical.batteryTerminalV().value_or(batteryDepleted ? 0.0 : source);
    auto &inputs = m_vehicle.chargingSignals;
    inputs.eld = m_electrical.signal(QStringLiteral("eld"));
    inputs.altL = m_electrical.signal(QStringLiteral("alt_l"));
    inputs.altF = m_electrical.signal(QStringLiteral("alt_f"));
    inputs.altC = m_electrical.signal(QStringLiteral("alt_c"));
    m_vehicle.oilSwitchVolts = m_electrical.signal(QStringLiteral("oil_pressure"));
    auto &power = m_vehicle.pcmPower;
    power.etcsPower = m_electrical.signal(QStringLiteral("etcs_power"));
    power.driveA = m_electrical.consumerCurrentA(QStringLiteral("throttle_drive"));
    power.returnA = m_electrical.consumerCurrentA(QStringLiteral("throttle_return"));
    power.afHeater = m_electrical.signal(QStringLiteral("af_heater"));
    power.ho2sHeater = m_electrical.signal(QStringLiteral("ho2s_heater"));
    if (heaters) {
        power.afHeaterSupplied = m_electrical.supplied(QStringLiteral("af_heater"));
        power.ho2sHeaterSupplied = m_electrical.supplied(QStringLiteral("ho2s_heater"));
    }
    if (coils) {
        static const QStringList ids{QStringLiteral("ignition_coil_1"), QStringLiteral("ignition_coil_2"),
                                     QStringLiteral("ignition_coil_3"), QStringLiteral("ignition_coil_4")};
        for (size_t i = 0; i < power.coilSupplied.size(); ++i)
            power.coilSupplied[i] = m_electrical.supplied(ids.at(static_cast<qsizetype>(i)));
    }
    m_vehicle.throttleActuatorAvailable = m_electrical.supplied(QStringLiteral("throttle_actuator"));
    for (Ecu *e : ecus()) {
        const auto &identity = e->identity();
        e->setCircuitSupply((!ignition && !identity.alwaysPowered) || m_electrical.supplied(identity.name));
    }
    m_vehicle.starterSupplyAvailable = m_electrical.supplied(QStringLiteral("starter"));
    m_vehicle.fuelPumpAvailable = m_electrical.supplied(QStringLiteral("fuel_pump"));
    m_vehicle.alternatorOutputAvailable = m_electrical.supplied(QStringLiteral("alternator"));
}

void Simulation::updateCircuitSensors()
{
    // Each wired sensor hands its nominal pin voltage to the circuit (used from the next solve),
    // and the ECU reads what the wiring delivers to its terminal.
    if (!m_electrical.fitted()) return;
    QHash<QString, double> targets;
    for (const QString &id : m_electrical.sensorIds()) {
        Sensor *s = m_sensors.circuitSensor(id);
        if (!s || !s->config().wired) continue;
        targets.insert(id, s->nominalVoltage());
        s->setCircuitVoltage(m_electrical.sensorSignal(id).value_or(0.0));
    }
    m_electrical.setSensorTargets(targets);
}

void Simulation::run(int milliseconds)
{
    for (int i = 0; i < milliseconds; ++i)
        step();
}

double Simulation::signal(const QString &name, double fallback) const
{
    return m_signals.value(name, fallback);
}

qint64 Simulation::signalAgeMs(const QString &name) const
{
    auto it = m_signalTimeUs.constFind(name);
    return it == m_signalTimeUs.cend() ? -1 : std::max<qint64>(0, (m_timeUs - it.value()) / 1000);
}

// --- fault injection ----------------------------------------------------------

void Simulation::buildFaultTargets()
{
    for (const auto &value : m_electrical.definition().value("branches").toArray()) {
        const auto b = value.toObject();
        const QString id = b.value("id").toString();
        m_targets.append({id, b.value("name").toString(), QStringLiteral("ECM"), FaultTarget::Kind::Component,
            QStringLiteral("V / A"), m_electrical.faultTypes(id), QStringLiteral("CIR")});
    }
    const QList<FaultType> analog = {FaultType::OpenCircuit, FaultType::ShortToGround, FaultType::ShortToBattery,
        FaultType::Stuck, FaultType::Offset, FaultType::Gain, FaultType::Noise, FaultType::Intermittent,
        FaultType::Erratic};
    // A wired sensor's connections are circuit branches: only faults of the element itself remain.
    const QList<FaultType> element = {FaultType::Stuck, FaultType::Offset, FaultType::Gain, FaultType::Noise,
        FaultType::Erratic};
    for (Sensor *s : m_sensors.all()) {
        const Sensor::Config &c = s->config();
        QList<FaultType> types = c.wired ? element : analog;
        if (c.id == QLatin1String("sas"))
            types.append(FaultType::Unconfigured); // wheel alignment: steering wheel re-centred, sensor not
        m_targets.append({c.id, c.name, c.ecu, FaultTarget::Kind::Sensor, c.unit, types, c.label});
    }
    const QList<FaultType> failure = {FaultType::Failure};
    m_targets.append({QStringLiteral("alternator"), QStringLiteral("Alternator"), QStringLiteral("ECM"),
        FaultTarget::Kind::Component, {}, failure, QStringLiteral("ALT")});
    m_targets.append({QStringLiteral("cooling"), QStringLiteral("Cooling system (water pump)"),
        QStringLiteral("ECM"), FaultTarget::Kind::Component, {}, failure, QStringLiteral("PUMP")});
    m_targets.append({QStringLiteral("bulb_low_left"),
        m_config.motorcycle() ? QStringLiteral("Headlamp low beam bulb") : QStringLiteral("Left low beam bulb"),
        QStringLiteral("BCM"), FaultTarget::Kind::Component, {}, failure, QStringLiteral("BULB")});
    m_targets.append({QStringLiteral("oil_pump"), QStringLiteral("Oil pump (low oil pressure)"), QStringLiteral("ECM"),
        FaultTarget::Kind::Component, {}, failure, QStringLiteral("OIL")});
    if (m_vehicle.params().parkBrake)
        m_targets.append({QStringLiteral("park_brake_switch"), QStringLiteral("Park brake switch (stuck closed)"),
            QStringLiteral("BCM"), FaultTarget::Kind::Component, {}, failure, QStringLiteral("PB")});
    if (m_config.has(Equipment::EngineObd)) {
        m_targets.append({QStringLiteral("intake_leak"), QStringLiteral("Intake hose (vacuum leak)"), QStringLiteral("ECM"),
            FaultTarget::Kind::Component, {}, failure, QStringLiteral("VAC")});
        m_targets.append({QStringLiteral("ignition_coils"), QStringLiteral("Ignition coils"), QStringLiteral("ECM"),
            FaultTarget::Kind::Component, {}, {FaultType::Misfire}, QStringLiteral("COIL")});
    }
    if (m_config.has(Equipment::Srs)) {
        const QList<FaultType> squibFaults = {FaultType::OpenCircuit, FaultType::ShortToGround};
        m_targets.append({QStringLiteral("airbag_driver"), QStringLiteral("Driver airbag squib circuit"),
            QStringLiteral("SRS"), FaultTarget::Kind::Component, {}, squibFaults, QStringLiteral("AB")});
        m_targets.append({QStringLiteral("airbag_passenger"), QStringLiteral("Passenger airbag squib circuit"),
            QStringLiteral("SRS"), FaultTarget::Kind::Component, {}, squibFaults, QStringLiteral("AB")});
        m_targets.append({QStringLiteral("belt_switch"), QStringLiteral("Driver seat belt buckle switch"),
            QStringLiteral("SRS"), FaultTarget::Kind::Component, {}, {FaultType::OpenCircuit}, QStringLiteral("BELT")});
    }
    m_targets.append({QStringLiteral("tyres"), QStringLiteral("Tyres (slow puncture)"), QString(),
        FaultTarget::Kind::Component, {}, {FaultType::Leak}, QStringLiteral("TYRE")});
    if (m_config.has(Equipment::Tpms)) {
        static const char *kWheels[4] = {"fl", "fr", "rl", "rr"};
        for (int i = 0; i < 4; ++i)
            m_targets.append({QStringLiteral("tpms_") + QLatin1String(kWheels[i]),
                QStringLiteral("TPMS sensor ") + QString::fromLatin1(kWheels[i]).toUpper(), QStringLiteral("BCM"),
                FaultTarget::Kind::Component, {}, {FaultType::Failure, FaultType::Unconfigured}, QStringLiteral("TP")});
    }
    m_targets.append({QStringLiteral("throttle_body"), QStringLiteral("Throttle body (electronic throttle)"),
        QStringLiteral("ECM"), FaultTarget::Kind::Component, {}, {FaultType::Unconfigured}, QStringLiteral("THR")});
    for (Ecu *e : ecus()) {
        const QString name = e->identity().name;
        QList<FaultType> ecuFaults = {FaultType::PowerLoss, FaultType::BusOff};
        if (e->hasCoding())
            ecuFaults.append(FaultType::Unconfigured);
        m_targets.append({name.toLower(), name + QStringLiteral(" - ") + e->identity().description, name,
            FaultTarget::Kind::Ecu, {}, ecuFaults, name});
    }
    m_targets.append({QStringLiteral("abs_e2e"), QStringLiteral("ABS wheel speed message protection"),
        QStringLiteral("ABS"), FaultTarget::Kind::Network, {},
        {FaultType::FrozenCounter, FaultType::BadChecksum}, QStringLiteral("E2E")});
    m_targets.append({QStringLiteral("can_bus"), QStringLiteral("CAN bus wiring"), QString(),
        FaultTarget::Kind::Network, {}, {FaultType::BusShort}, QStringLiteral("CAN")});
}

const FaultTarget *Simulation::faultTarget(const QString &id) const
{
    for (const FaultTarget &t : m_targets)
        if (t.id == id)
            return &t;
    return nullptr;
}

void Simulation::applyFault(const QString &id, const Fault &fault)
{
    const bool on = fault.type != FaultType::None;
    if (m_electrical.contains(id)) {
        m_electrical.setFault(id, fault);
    } else if (Sensor *s = m_sensors.byId(id)) {
        if (id == QLatin1String("sas") && fault.type == FaultType::Unconfigured)
            m_vehicle.sasMountOffset += 15.0; // the sensor now reads 15 deg more with the wheel straight
        else
            s->setFault(fault);
    } else if (id == QLatin1String("alternator")) {
        m_vehicle.alternatorFailed = on;
    } else if (id == QLatin1String("cooling")) {
        m_vehicle.coolingFailed = on;
    } else if (id == QLatin1String("bulb_low_left")) {
        m_vehicle.bulbLowLeftOpen = on;
        m_electrical.setLoadOpen(QStringLiteral("low_beam_left"), on);
    } else if (id == QLatin1String("intake_leak")) {
        m_vehicle.vacuumLeakGps = on ? 1.2 : 0.0; // a cracked hose: about half the idle air again
    } else if (id == QLatin1String("ignition_coils")) {
        m_vehicle.misfireCylinder = on ? std::clamp(fault.hasP1 ? static_cast<int>(fault.p1) : 3, 1, 4) : 0;
    } else if (id == QLatin1String("airbag_driver") || id == QLatin1String("airbag_passenger")) {
        // Open: connector or clock spring; short: the two igniter leads touch.
        const size_t i = id == QLatin1String("airbag_driver") ? 0 : 1;
        const double nominal = i == 0 ? 2.2 : 2.3;
        m_vehicle.squibOhms[i] = fault.type == FaultType::OpenCircuit ? 1e6
            : fault.type == FaultType::ShortToGround                  ? 0.3
                                                                      : nominal;
    } else if (id == QLatin1String("belt_switch")) {
        m_vehicle.beltSwitchOpen = on;
    } else if (id == QLatin1String("tyres")) {
        if (on) {
            // p1 numbers the fitted tyres in channel order: 1 FL .. 4 RR, on a motorcycle 1 front, 2 rear.
            QList<int> channels;
            for (int i = 0; i < 4; ++i)
                if (m_vehicle.params().wheelFitted[static_cast<size_t>(i)])
                    channels.append(i);
            const int tyre = std::clamp(fault.hasP1 ? static_cast<int>(fault.p1) : 1, 1, static_cast<int>(channels.size()));
            m_vehicle.tyreLeakBarPerS[static_cast<size_t>(channels.at(tyre - 1))] = 0.01; // 0.6 bar a minute
        } else {
            // Repaired and inflated to the placard again.
            m_vehicle.tyreLeakBarPerS = {};
            for (int i = 0; i < 4; ++i)
                m_vehicle.setTyrePressureCold(i, std::max(m_vehicle.tyrePressureCold(i), m_vehicle.params().placardBar));
        }
    } else if (id.startsWith(QLatin1String("tpms_"))) {
        const qsizetype wheel = QStringList{QStringLiteral("tpms_fl"), QStringLiteral("tpms_fr"),
            QStringLiteral("tpms_rl"), QStringLiteral("tpms_rr")}.indexOf(id);
        TpmsSensor &sensor = m_sensors.tpms[static_cast<size_t>(std::max<qsizetype>(0, wheel))];
        // Failure: flat battery, silent. Unconfigured: a new sensor with its own ID. Repair puts
        // the configured sensor back - after a relearn that is the new one, not the factory part.
        sensor.dead = fault.type == FaultType::Failure;
        sensor.id = fault.type == FaultType::Unconfigured ? sensor.installedId ^ 0x00777700u : sensor.installedId;
    } else if (id == QLatin1String("oil_pump")) {
        m_vehicle.oilPumpFailed = on;
    } else if (id == QLatin1String("park_brake_switch")) {
        m_vehicle.parkBrakeSwitchStuck = on;
    } else if (id == QLatin1String("throttle_body")) {
        // New throttle body: its closed position is unknown. Repair = the old, adapted one is back.
        m_ecm->setThrottleAdapted(!on);
    } else if (id == QLatin1String("abs_e2e")) {
        m_abs->faultFrozenCounter = fault.type == FaultType::FrozenCounter;
        m_abs->faultBadChecksum = fault.type == FaultType::BadChecksum;
    } else if (id == QLatin1String("can_bus")) {
        m_bus.setBusFailure(on);
    } else if (Ecu *e = ecu(id)) {
        e->setPowerFault(fault.type == FaultType::PowerLoss);
        e->setBusOff(fault.type == FaultType::BusOff);
        e->setCodingBlank(fault.type == FaultType::Unconfigured);
    }
}

bool Simulation::injectFault(const QString &targetId, const Fault &fault)
{
    const FaultTarget *target = faultTarget(targetId);
    if (!target || !target->faultTypes.contains(fault.type))
        return false;
    if (fault.type == FaultType::Resistance && fault.hasP1
        && (!std::isfinite(fault.p1) || fault.p1 < 0 || fault.p1 > 1e6)) return false;
    if (m_electrical.contains(targetId))
        m_activeFaults.removeIf([&](const ActiveFault &active) { return active.targetId == targetId; });
    else
        clearFault(targetId);
    applyFault(targetId, fault);
    m_activeFaults.append({targetId, fault});
    return true;
}

void Simulation::clearFault(const QString &targetId)
{
    m_electrical.repair(targetId);
    for (qsizetype i = 0; i < m_activeFaults.size(); ++i) {
        if (m_activeFaults.at(i).targetId == targetId) {
            // Undoing the wheel alignment puts the steering wheel back where the sensor expects it.
            // Relative, because a calibration in between may have learned an earlier offset.
            if (targetId == QLatin1String("sas") && m_activeFaults.at(i).fault.type == FaultType::Unconfigured)
                m_vehicle.sasMountOffset -= 15.0;
            m_activeFaults.removeAt(i);
            applyFault(targetId, {});
            return;
        }
    }
}

void Simulation::clearAllFaults()
{
    const QList<ActiveFault> faults = m_activeFaults;
    for (const ActiveFault &f : faults)
        clearFault(f.targetId);
    m_electrical.repairAll();
}

// --- replay -------------------------------------------------------------------

void Simulation::startReplay(const QList<BusFrame> &frames)
{
    // The log takes the place of the transmitting ECUs; only the cluster keeps listening.
    for (Ecu *e : ecus())
        if (e != m_ipc.get())
            e->setPowerFault(true);
    m_driver.ignition = Ignition::On;
    m_replayer->start(frames, m_timeUs);
}

void Simulation::stopReplay()
{
    if (!m_replayer->active())
        return;
    m_replayer->stop();
    for (Ecu *e : ecus()) {
        bool faulted = false;
        for (const ActiveFault &f : std::as_const(m_activeFaults))
            faulted = faulted || (f.targetId == e->identity().name.toLower() && f.fault.type == FaultType::PowerLoss);
        e->setPowerFault(faulted);
    }
}

} // namespace ecusim
