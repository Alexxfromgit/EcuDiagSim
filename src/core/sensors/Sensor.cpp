#include "sensors/Sensor.h"

#include <QJsonArray>

#include "vehicle/VehicleModel.h"
#include "vehicle/VehicleParameters.h"

#include <algorithm>
#include <cmath>

namespace ecusim {

namespace {
constexpr double kGenericMafMaxGps = 200.0; ///< the meter fitted to the generic engines

struct FaultName
{
    FaultType type;
    const char *name;
    const char *label;
};
constexpr FaultName kFaultNames[] = {
    {FaultType::None, "none", "None"},
    {FaultType::Stuck, "stuck", "Stuck value"},
    {FaultType::Offset, "offset", "Offset"},
    {FaultType::Gain, "gain", "Gain error"},
    {FaultType::Noise, "noise", "Noise"},
    {FaultType::OpenCircuit, "open", "Open circuit"},
    {FaultType::ShortToGround, "short_gnd", "Short to ground"},
    {FaultType::ShortToBattery, "short_bat", "Short to battery"},
    {FaultType::Intermittent, "intermittent", "Intermittent contact"},
    {FaultType::Erratic, "erratic", "Erratic signal"},
    {FaultType::Resistance, "resistance", "Added resistance (ohms)"},
    {FaultType::Failure, "failure", "Component failure"},
    {FaultType::PowerLoss, "power_loss", "Power supply lost"},
    {FaultType::BusOff, "bus_off", "CAN bus-off"},
    {FaultType::FrozenCounter, "frozen_counter", "Alive counter frozen"},
    {FaultType::BadChecksum, "bad_checksum", "Wrong checksum"},
    {FaultType::BusShort, "bus_short", "CAN wiring short"},
    {FaultType::Unconfigured, "unconfigured", "Replaced, not configured"},
    {FaultType::Misfire, "misfire", "Misfire (cylinder)"},
    {FaultType::Leak, "leak", "Slow puncture (tyre)"},
};
} // namespace

QString faultTypeName(FaultType type)
{
    for (const auto &f : kFaultNames)
        if (f.type == type)
            return QString::fromLatin1(f.name);
    return QStringLiteral("none");
}

QString faultTypeLabel(FaultType type)
{
    for (const auto &f : kFaultNames)
        if (f.type == type)
            return QString::fromLatin1(f.label);
    return QStringLiteral("None");
}

FaultType faultTypeFromName(const QString &name)
{
    for (const auto &f : kFaultNames)
        if (name.compare(QLatin1String(f.name), Qt::CaseInsensitive) == 0)
            return f.type;
    return FaultType::None;
}

Sensor::Sensor(Config config)
    : m_config(std::move(config))
{
    // Give every sensor its own reproducible noise sequence.
    m_rng.seed(static_cast<unsigned>(qHash(m_config.id)));
}

double Sensor::toVoltage(double phys) const
{
    const auto &c = m_config.curve;
    if (c.size() >= 2) {
        if (phys <= c.first().x()) return c.first().y();
        for (qsizetype i = 1; i < c.size(); ++i)
            if (phys <= c[i].x())
                return c[i - 1].y() + (phys - c[i - 1].x()) / (c[i].x() - c[i - 1].x()) * (c[i].y() - c[i - 1].y());
        return c.last().y();
    }
    const double span = m_config.physMax - m_config.physMin;
    const double t = std::clamp((phys - m_config.physMin) / span, 0.0, 1.0);
    return m_config.voltsAtMin + t * (m_config.voltsAtMax - m_config.voltsAtMin);
}

double Sensor::toPhysical(double volts) const
{
    const auto &c = m_config.curve;
    if (c.size() >= 2) {
        // The volts are monotonic (rising or falling): clamp to the ends, interpolate between.
        const bool rising = c.last().y() > c.first().y();
        const auto beyond = [&](double v, double end) { return rising ? v >= end : v <= end; };
        if (!beyond(volts, c.first().y())) return c.first().x();
        for (qsizetype i = 1; i < c.size(); ++i)
            if (beyond(c[i].y(), volts))
                return c[i - 1].x() + (volts - c[i - 1].y()) / (c[i].y() - c[i - 1].y()) * (c[i].x() - c[i - 1].x());
        return c.last().x();
    }
    const double span = m_config.voltsAtMax - m_config.voltsAtMin;
    const double t = std::clamp((volts - m_config.voltsAtMin) / span, 0.0, 1.0);
    return m_config.physMin + t * (m_config.physMax - m_config.physMin);
}

void Sensor::setCircuitVoltage(double volts)
{
    m_voltage = std::clamp(volts, 0.0, 5.0); // the ADC input is clamped to its reference
    if (!m_config.digital) {
        m_value = toPhysical(m_voltage);
        return;
    }
    if (m_value <= 0.0) { // not turning: no pulses expected
        m_circuit = CircuitState::Ok;
        return;
    }
    if (m_voltage > m_config.lowVolts && m_voltage < m_config.highVolts) return;
    m_circuit = m_voltage >= m_config.highVolts ? CircuitState::Open : CircuitState::ShortGround;
    m_value = 0.0;
}

void Sensor::setFault(const Fault &fault)
{
    m_fault = fault;
    m_stuckCaptured = false;
}

void Sensor::update(double trueValue, qint64 nowMs)
{
    m_true = trueValue;
    double phys = trueValue;
    m_circuit = CircuitState::Ok;

    switch (m_fault.type) {
    case FaultType::Stuck:
        if (!m_stuckCaptured) {
            m_stuckValue = m_fault.hasP1 ? m_fault.p1 : trueValue;
            m_stuckCaptured = true;
        }
        phys = m_stuckValue;
        break;
    case FaultType::Offset:
        phys += m_fault.p1;
        break;
    case FaultType::Gain:
        phys *= m_fault.hasP1 ? m_fault.p1 : 0.5;
        break;
    case FaultType::Noise: {
        const double sigma = m_fault.hasP1 ? m_fault.p1 : 0.05 * (m_config.physMax - m_config.physMin);
        // Box-Muller instead of std::normal_distribution: identical on every standard library.
        const double u1 = std::max(1e-12, m_rng() / 4294967296.0);
        const double u2 = m_rng() / 4294967296.0;
        phys += sigma * std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586 * u2);
        break;
    }
    case FaultType::Erratic:
        if (nowMs % 50 == 0)
            m_erraticValue = m_config.physMin + (m_rng() / 4294967296.0) * (m_config.physMax - m_config.physMin);
        phys = m_erraticValue;
        break;
    case FaultType::OpenCircuit:
        m_circuit = CircuitState::Open;
        break;
    case FaultType::ShortToGround:
        m_circuit = CircuitState::ShortGround;
        break;
    case FaultType::ShortToBattery:
        m_circuit = CircuitState::ShortBattery;
        break;
    case FaultType::Intermittent: {
        const qint64 period = std::max<qint64>(20, m_fault.hasP1 ? static_cast<qint64>(m_fault.p1) : 400);
        const double duty = m_fault.p2 > 0.0 ? std::clamp(m_fault.p2, 0.05, 0.95) : 0.5;
        if (static_cast<double>(nowMs % period) < duty * static_cast<double>(period))
            m_circuit = CircuitState::Open;
        break;
    }
    default:
        break;
    }

    if (m_config.digital) {
        m_voltage = 0.0;
        m_value = m_circuit == CircuitState::Ok ? std::clamp(phys, m_config.physMin, m_config.physMax) : 0.0;
        m_nominal = m_value > 0.0 ? 2.5 : 0.0; // average of a 0-5 V pulse train while turning
        return;
    }

    switch (m_circuit) {
    case CircuitState::Ok:
        m_voltage = toVoltage(phys);
        break;
    case CircuitState::Open:
        m_voltage = m_config.openVolts;
        break;
    case CircuitState::ShortGround:
        m_voltage = 0.0;
        break;
    case CircuitState::ShortBattery:
        m_voltage = 5.0; // ADC input is clamped to the reference voltage
        break;
    }
    m_nominal = m_voltage;
    m_value = toPhysical(m_voltage);
}

SensorSet::SensorSet()
{
    const char *wheelIds[4] = {"wss_fl", "wss_fr", "wss_rl", "wss_rr"};
    const char *wheelNames[4] = {"Wheel speed sensor FL", "Wheel speed sensor FR", "Wheel speed sensor RL",
        "Wheel speed sensor RR"};
    for (size_t i = 0; i < 4; ++i) {
        Sensor::Config c;
        c.id = QString::fromLatin1(wheelIds[i]);
        c.name = QString::fromLatin1(wheelNames[i]);
        c.unit = QStringLiteral("km/h");
        c.ecu = QStringLiteral("ABS");
        c.physMin = 0.0;
        c.physMax = 400.0;
        c.digital = true;
        c.shortName = QStringLiteral("Wheel ") + QString::fromLatin1(wheelIds[i] + 4).toUpper();
        c.label = QStringLiteral("WSS");
        wss[i] = Sensor(c);
    }
    // NTC thermistors against a pull-up: cold = high voltage.
    ect = Sensor({QStringLiteral("ect"), QStringLiteral("Coolant temperature sensor"), QStringLiteral("°C"),
        QStringLiteral("ECM"), -40.0, 150.0, 4.5, 0.5, 5.0, false, QStringLiteral("Coolant"), QStringLiteral("ECT")});
    ect2 = Sensor({QStringLiteral("ect2"), QStringLiteral("Coolant temperature sensor 2 (radiator outlet)"),
        QStringLiteral("°C"), QStringLiteral("ECM"), -40.0, 150.0, 4.5, 0.5, 5.0, false, QStringLiteral("Radiator coolant"),
        QStringLiteral("ECT2"), false});
    tft = Sensor({QStringLiteral("tft"), QStringLiteral("Transmission fluid temp. sensor"), QStringLiteral("°C"),
        QStringLiteral("TCM"), -40.0, 150.0, 4.5, 0.5, 5.0, false, QStringLiteral("Trans. fluid"), QStringLiteral("TFT")});
    // Potentiometer with a pull-down in the ECU: unplugged reads 0 V.
    tps = Sensor({QStringLiteral("tps"), QStringLiteral("Throttle position sensor"), QStringLiteral("%"),
        QStringLiteral("ECM"), 0.0, 100.0, 0.5, 4.5, 0.0, false, QStringLiteral("Throttle"), QStringLiteral("TPS")});
    // Pressure sensor, 0.5..4.5 V for 0..10 bar, pull-down in the ECM: unplugged reads 0 V.
    eop = Sensor({QStringLiteral("eop"), QStringLiteral("Oil pressure sensor"), QStringLiteral("bar"),
        QStringLiteral("ECM"), 0.0, 10.0, 0.5, 4.5, 0.0, false, QStringLiteral("Oil pressure"), QStringLiteral("EOP")});
    // Float arm on a resistor track against a pull-up: empty = high voltage, so a broken wire
    // reads "empty", never "full".
    fls = Sensor({QStringLiteral("fls"), QStringLiteral("Fuel level sender"), QStringLiteral("l"), QStringLiteral("ECM"),
        0.0, VehicleModel::kTankLitres, 4.5, 0.5, 5.0, false, QStringLiteral("Fuel level"), QStringLiteral("FUEL")});
    // Hot-film air flow meter, 0.5..4.5 V for 0..200 g/s, pull-down: unplugged reads 0 V.
    maf = Sensor({QStringLiteral("maf"), QStringLiteral("Mass air flow sensor"), QStringLiteral("g/s"),
        QStringLiteral("ECM"), 0.0, kGenericMafMaxGps, 0.5, 4.5, 0.0, false, QStringLiteral("Air flow"), QStringLiteral("MAF"), false});
    // Narrowband zirconia cell: the value is its voltage. The ECM biases the input to 0.45 V,
    // so an open circuit sits in the middle and never switches.
    o2 = Sensor({QStringLiteral("o2"), QStringLiteral("Oxygen sensor B1S1"), QStringLiteral("V"), QStringLiteral("ECM"),
        0.0, 1.0, 0.0, 1.0, 0.45, false, QStringLiteral("O2 B1S1"), QStringLiteral("O2"), false});
    // Stability control sensors, 0.5..4.5 V over the range, pull-down: unplugged reads 0 V.
    sas = Sensor({QStringLiteral("sas"), QStringLiteral("Steering angle sensor"), QStringLiteral("deg"),
        QStringLiteral("ABS"), -780.0, 780.0, 0.5, 4.5, 0.0, false, QStringLiteral("Steering angle"), QStringLiteral("SAS"), false});
    yaw = Sensor({QStringLiteral("yaw"), QStringLiteral("Yaw rate sensor"), QStringLiteral("deg/s"), QStringLiteral("ABS"),
        -100.0, 100.0, 0.5, 4.5, 0.0, false, QStringLiteral("Yaw rate"), QStringLiteral("YAW"), false});
    // Sourced-profile sensors: generic linear characteristics until a circuit supplies its own.
    iat = Sensor({QStringLiteral("iat"), QStringLiteral("Intake air temperature sensor"), QStringLiteral("°C"),
        QStringLiteral("ECM"), -40.0, 150.0, 4.5, 0.5, 5.0, false, QStringLiteral("Intake air"), QStringLiteral("IAT"), false});
    map = Sensor({QStringLiteral("map"), QStringLiteral("Manifold absolute pressure sensor"), QStringLiteral("kPa"),
        QStringLiteral("ECM"), 10.0, 120.0, 0.5, 4.5, 0.0, false, QStringLiteral("Manifold pressure"), QStringLiteral("MAP"), false});
    tpsB = Sensor({QStringLiteral("tps_b"), QStringLiteral("Throttle position sensor B"), QStringLiteral("%"),
        QStringLiteral("ECM"), 0.0, 100.0, 0.5, 4.5, 0.0, false, QStringLiteral("Throttle B"), QStringLiteral("TPS"), false});
    appA = Sensor({QStringLiteral("app_a"), QStringLiteral("Accelerator pedal position sensor A"), QStringLiteral("%"),
        QStringLiteral("ECM"), 0.0, 100.0, 0.5, 4.5, 0.0, false, QStringLiteral("Pedal A"), QStringLiteral("APP"), false});
    appB = Sensor({QStringLiteral("app_b"), QStringLiteral("Accelerator pedal position sensor B"), QStringLiteral("%"),
        QStringLiteral("ECM"), 0.0, 100.0, 0.5, 4.5, 0.0, false, QStringLiteral("Pedal B"), QStringLiteral("APP"), false});
    ckp = Sensor({QStringLiteral("ckp"), QStringLiteral("Crankshaft position sensor"), QStringLiteral("rpm"),
        QStringLiteral("ECM"), 0.0, 8000.0, 0.0, 0.0, 0.0, true, QStringLiteral("Crankshaft"), QStringLiteral("CKP")});
    // Digital sensors fitted only when a circuit wires them: their pulses follow the engine speed.
    // The knock sensor's vibration signal is represented the same way (activity while turning).
    cmpA = Sensor({QStringLiteral("cmp_a"), QStringLiteral("Camshaft position sensor A (intake)"), QStringLiteral("rpm"),
        QStringLiteral("ECM"), 0.0, 8000.0, 0.0, 0.0, 0.0, true, QStringLiteral("Camshaft A"), QStringLiteral("CMP"), false});
    cmpB = Sensor({QStringLiteral("cmp_b"), QStringLiteral("Camshaft position sensor B (exhaust)"), QStringLiteral("rpm"),
        QStringLiteral("ECM"), 0.0, 8000.0, 0.0, 0.0, 0.0, true, QStringLiteral("Camshaft B"), QStringLiteral("CMP"), false});
    ks = Sensor({QStringLiteral("ks"), QStringLiteral("Knock sensor"), QStringLiteral("rpm"), QStringLiteral("ECM"), 0.0,
        8000.0, 0.0, 0.0, 0.0, true, QStringLiteral("Knock sensor"), QStringLiteral("KS"), false});
    // Rider switches: 0.5 V off, 4.5 V active through a resistor ladder, pull-up in the ECM, so
    // an open circuit (5 V) and a short to ground (0 V) are both outside the valid window.
    const auto riderSwitch = [](const char *id, const char *name, const char *shortName, const char *label) {
        return Sensor({QString::fromLatin1(id), QString::fromLatin1(name), {}, QStringLiteral("ECM"), 0.0, 1.0, 0.5,
            4.5, 5.0, false, QString::fromLatin1(shortName), QString::fromLatin1(label), false});
    };
    // Gear position: a resistor ladder, -1 (R) .. 6 over 0.5..4.5 V, pull-up in the ECM. Open
    // circuit (5 V) and short to ground (0 V) are outside the window: the gear is then unknown.
    gearPos = Sensor({QStringLiteral("gear_position"), QStringLiteral("Gear position sensor"), {}, QStringLiteral("ECM"),
        -1.0, 6.0, 0.5, 4.5, 5.0, false, QStringLiteral("Gear position"), QStringLiteral("GEAR"), false});
    stand = riderSwitch("side_stand", "Side stand switch", "Stand down", "STAND");
    clutchSwitch = riderSwitch("clutch_switch", "Clutch lever switch", "Clutch pulled", "CLUTCH");
    stopSwitch = riderSwitch("engine_stop", "Engine stop switch", "Engine stop", "STOP");
    tilt = riderSwitch("tilt", "Tip-over sensor", "Tipped over", "TILT");
}

void SensorSet::update(const VehicleModel &vehicle, const DriverInputs &driver, qint64 nowMs)
{
    for (int i = 0; i < 4; ++i)
        wss[static_cast<size_t>(i)].update(vehicle.wheelSpeedKph(i), nowMs);
    ect.update(vehicle.coolantTemp(), nowMs);
    tps.update(vehicle.throttlePos() * 100.0, nowMs);
    ckp.update(vehicle.engineRpm(), nowMs);
    tft.update(vehicle.transTemp(), nowMs);
    if (gearPos.config().fitted)
        gearPos.update(vehicle.engagedGear(), nowMs);
    eop.update(vehicle.oilPressureBar(), nowMs);
    fls.update(vehicle.fuelLevel(), nowMs);
    if (sas.config().fitted) {
        sas.update(vehicle.steeringWheelAngle() + vehicle.sasMountOffset, nowMs);
        yaw.update(vehicle.yawRate(), nowMs);
    }
    if (maf.config().fitted) {
        maf.update(vehicle.airMassGps(), nowMs);
        o2.update(vehicle.o2SensorVolts(), nowMs);
    }
    if (iat.config().fitted) iat.update(vehicle.intakeAirTemp(), nowMs);
    if (ect2.config().fitted) ect2.update(vehicle.radiatorOutletTemp(), nowMs);
    if (map.config().fitted) map.update(vehicle.manifoldPressureKpa(), nowMs);
    if (tpsB.config().fitted) tpsB.update(vehicle.throttlePos() * 100.0, nowMs);
    const double pedal = std::clamp(driver.throttlePedal, 0.0, 1.0) * 100.0;
    if (appA.config().fitted) appA.update(pedal, nowMs);
    if (appB.config().fitted) appB.update(pedal, nowMs);
    for (Sensor *s : {&cmpA, &cmpB, &ks})
        if (s->config().fitted) s->update(vehicle.engineRpm(), nowMs);
    if (riderControls()) {
        stand.update(driver.sideStand ? 1.0 : 0.0, nowMs);
        clutchSwitch.update(driver.clutch > DriverInputs::kClutchDisengaged ? 1.0 : 0.0, nowMs);
        stopSwitch.update(driver.engineStop ? 1.0 : 0.0, nowMs);
        tilt.update(driver.tippedOver ? 1.0 : 0.0, nowMs);
    }
}

void SensorSet::fitEsc(bool fitted)
{
    for (Sensor *s : {&sas, &yaw}) {
        Sensor::Config c = s->config();
        c.fitted = fitted;
        *s = Sensor(c);
    }
}

Sensor *SensorSet::circuitSensor(const QString &id)
{
    if (id == QLatin1String("ect")) return &ect;
    if (id == QLatin1String("ect2")) return &ect2;
    if (id == QLatin1String("ckp")) return &ckp;
    if (id == QLatin1String("iat")) return &iat;
    if (id == QLatin1String("map")) return &map;
    if (id == QLatin1String("maf")) return &maf;
    if (id == QLatin1String("tps")) return &tps;
    if (id == QLatin1String("tps_b")) return &tpsB;
    if (id == QLatin1String("app_a")) return &appA;
    if (id == QLatin1String("app_b")) return &appB;
    if (id == QLatin1String("cmp_a")) return &cmpA;
    if (id == QLatin1String("cmp_b")) return &cmpB;
    if (id == QLatin1String("ks")) return &ks;
    return nullptr;
}

void SensorSet::fitCircuit(const QJsonObject &sensors)
{
    for (auto it = sensors.begin(); it != sensors.end(); ++it) {
        Sensor *s = circuitSensor(it.key());
        // The air flow meter belongs to the engine OBD pack; without it the wiring stays unread.
        if (!s || (s == &maf && !maf.config().fitted)) continue;
        Sensor::Config c = s->config();
        c.fitted = c.wired = true;
        const auto input = it.value().toObject();
        c.lowVolts = input.value(QLatin1String("lowV")).toDouble(0.08);
        c.highVolts = input.value(QLatin1String("highV")).toDouble(4.92);
        c.curve.clear();
        for (const auto &point : it.value().toObject().value(QLatin1String("curve")).toArray())
            c.curve.append({point.toArray().at(0).toDouble(), point.toArray().at(1).toDouble()});
        if (c.curve.size() >= 2) {
            c.physMin = c.curve.first().x();
            c.physMax = c.curve.last().x();
        }
        *s = Sensor(c);
    }
}

void SensorSet::fitOilPressureSensor(bool fitted)
{
    Sensor::Config c = eop.config();
    c.fitted = fitted;
    eop = Sensor(c);
}

void SensorSet::fitKind(VehicleKind kind)
{
    const VehicleParameters &p = VehicleParameters::of(kind);
    const auto refit = [](Sensor &sensor, auto change) {
        Sensor::Config c = sensor.config();
        change(c);
        sensor = Sensor(c);
    };
    // Only an automatic gearbox has a fluid temperature sensor (in its control unit's loom).
    refit(tft, [&](Sensor::Config &c) { c.fitted = kind == VehicleKind::AutomaticCar; });
    refit(gearPos, [&](Sensor::Config &c) { c.fitted = kind != VehicleKind::AutomaticCar; });
    refit(fls, [&](Sensor::Config &c) { c.physMax = p.tankL; });
    for (Sensor *s : {&ckp, &cmpA, &cmpB, &ks})
        refit(*s, [&](Sensor::Config &c) { c.physMax = p.ckpMaxRpm; });
    for (size_t i = 0; i < wss.size(); ++i)
        refit(wss[i], [&](Sensor::Config &c) { c.fitted = p.wheelFitted[i]; });
    const bool bike = kind == VehicleKind::Motorcycle;
    if (bike) {
        // Channel FL is the front wheel, RL the rear; the frame keeps its four-slot layout.
        refit(wss[0], [](Sensor::Config &c) { c.name = QStringLiteral("Front wheel speed sensor"); c.shortName = QStringLiteral("Wheel front"); });
        refit(wss[2], [](Sensor::Config &c) { c.name = QStringLiteral("Rear wheel speed sensor"); c.shortName = QStringLiteral("Wheel rear"); });
    }
    for (Sensor *s : {&stand, &clutchSwitch, &stopSwitch, &tilt})
        refit(*s, [&](Sensor::Config &c) { c.fitted = bike; });
}

void SensorSet::fitParameters(const VehicleParameters &parameters)
{
    auto fuel = fls.config();
    fuel.physMax = parameters.tankL;
    fls = Sensor(fuel);
    for (Sensor *s : {&ckp, &cmpA, &cmpB, &ks}) {
        auto c = s->config();
        c.physMax = parameters.ckpMaxRpm;
        *s = Sensor(c);
    }
    // A meter sized for the engine: the generic range unless a large engine draws more air.
    auto air = maf.config();
    air.physMax = std::max(kGenericMafMaxGps, std::ceil(maxEngineAirGps(parameters) * kMafHeadroom));
    maf = Sensor(air);
}

void SensorSet::fitEngineObd(bool fitted)
{
    for (Sensor *s : {&maf, &o2}) {
        Sensor::Config c = s->config();
        c.fitted = fitted;
        *s = Sensor(c);
    }
}

QList<Sensor *> SensorSet::all()
{
    // Table order: wheels, then the engine and transmission sensors.
    QList<Sensor *> list{&wss[0], &wss[1], &wss[2], &wss[3], &ckp, &cmpA, &cmpB, &ks, &ect, &ect2, &iat, &map, &tps,
        &tpsB, &appA, &appB};
    if (maf.config().fitted)
        list << &maf << &o2;
    if (sas.config().fitted)
        list << &sas << &yaw;
    list << &eop << &fls << &tft << &gearPos << &stand << &clutchSwitch << &stopSwitch << &tilt;
    list.removeIf([](Sensor *s) { return !s->config().fitted; });
    return list;
}

Sensor *SensorSet::byId(const QString &id)
{
    for (Sensor *s : all())
        if (s->config().id == id)
            return s;
    return nullptr;
}

} // namespace ecusim
