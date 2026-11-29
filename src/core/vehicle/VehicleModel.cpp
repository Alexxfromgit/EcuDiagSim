#include "vehicle/VehicleModel.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace ecusim {

namespace {
constexpr double kMass = 1500.0;        // kg
constexpr double kWheelRadius = 0.31;   // m
constexpr double kFinalDrive = 3.2;
constexpr double kDrivelineEff = 0.9;
constexpr double kCdA = 0.65;           // m^2
constexpr double kRollCoeff = 0.012;
constexpr double kAirDensity = 1.2;
constexpr double kGravity = 9.81;
constexpr double kMaxTraction = 0.55 * kMass * kGravity; // front axle grip
constexpr double kCrankRpm = 250.0;
constexpr std::array<double, 7> kRatios{0.0, 4.17, 2.34, 1.52, 1.14, 0.87, 0.69};
constexpr double kReverseRatio = 3.40;

double approach(double value, double target, double dt, double tau)
{
    return value + (target - value) * std::min(1.0, dt / tau);
}

double maxTorque(double rpm)
{
    const double x = (rpm - 3800.0) / 5200.0;
    return std::max(0.0, 260.0 * (1.0 - x * x));
}
} // namespace

double VehicleModel::gearRatio(int gear)
{
    if (gear < 0)
        return kReverseRatio;
    if (gear >= 1 && gear <= kGearCount)
        return kRatios[static_cast<size_t>(gear)];
    return 0.0;
}

double VehicleModel::speedKphFor(double rpm, int gear)
{
    const double ratio = gearRatio(gear);
    if (ratio <= 0.0)
        return 0.0;
    const double wheelRps = rpm / 60.0 / (ratio * kFinalDrive);
    return wheelRps * 2.0 * std::numbers::pi * kWheelRadius * 3.6;
}

double VehicleModel::expectedAirGps(double rpm, double throttle01)
{
    // 2.0 l four-stroke: one displacement every two revolutions, air at 1.2 g/l, 85 % filling;
    // the throttle plate sets the manifold pressure (the closed plate still lets idle air through).
    const double manifold = 0.16 + 0.84 * std::clamp(throttle01, 0.0, 1.0);
    return rpm / 120.0 * 2.0 * 1.2 * 0.85 * manifold;
}

double VehicleModel::o2SensorVolts() const
{
    if (!m_running)
        return 0.45; // cold or no exhaust flow: the ECM's bias voltage
    // A zirconia cell switches steeply around lambda = 1, between about 0.08 V and 0.86 V.
    return 0.47 + 0.39 * std::tanh((1.0 - m_lambda) * 40.0);
}

quint64 VehicleModel::misfires(int cylinder) const
{
    return cylinder >= 1 && cylinder <= 4 ? m_misfires[static_cast<size_t>(cylinder - 1)] : 0;
}

double VehicleModel::tyrePressure(int wheel) const
{
    const auto i = static_cast<size_t>(std::clamp(wheel, 0, 3));
    // Gay-Lussac on the absolute pressure: warm tyres read higher.
    const double absolute = (m_tyreCold[i] + 1.013) * (m_tyreTemp[i] + 273.15) / (kAmbientTemp + 273.15);
    return std::max(0.0, absolute - 1.013);
}

void VehicleModel::setTyrePressureCold(int wheel, double bar)
{
    m_tyreCold[static_cast<size_t>(std::clamp(wheel, 0, 3))] = std::clamp(bar, 0.0, 4.0);
}

double VehicleModel::surfaceMu(int surface)
{
    static constexpr double kMu[4] = {1.1, 0.7, 0.3, 0.12};
    return kMu[std::clamp(surface, 0, 3)];
}

double VehicleModel::wheelSpeedKph(int wheel) const
{
    // About 1 % less rolling radius per bar below the placard; correctly inflated = exactly 1.
    const auto i = static_cast<size_t>(std::clamp(wheel, 0, 3));
    const double deficit = std::max(0.0, kPlacardBar - m_tyreCold[i]);
    return m_wheelKph[i] / (1.0 - 0.01 * deficit);
}

void VehicleModel::crash()
{
    m_crashDeltaV = speedKph();
    m_speed = 0.0;
    ++m_crashCount;
}

void VehicleModel::setFuelLevel(double litres)
{
    m_fuel = std::clamp(litres, 0.0, tankLitres());
}

void VehicleModel::step(double dt, const DriverInputs &driver)
{
    // Profile parameters are illustrative training values, not Honda specifications.
    const bool bike = motorcycle();
    const double mass = bike ? 285.0 : kMass; // motorcycle includes rider
    const double finalDrive = bike ? 7.5 : kFinalDrive;
    const double redline = redlineRpm();
    const double idle = idleRpm();
    const double clutchDrive = manual() ? 1.0 - std::clamp(driver.clutch, 0.0, 1.0) : 1.0;
    if (m_exhaust[0] == 0.0 && m_exhaustIndex == 0)
        m_exhaust.fill(1.0);
    const bool ignitionOn = driver.ignition != Ignition::Off;

    // The manual valve selects P/R/N/D hydraulically; the TCM only picks the forward gear.
    switch (driver.selector) {
    case Selector::D:
        m_gear = std::clamp(gearCmd, 1, kGearCount);
        break;
    case Selector::R:
        m_gear = -1;
        break;
    default:
        m_gear = 0;
        break;
    }

    if (manual())
        m_gear = std::clamp(driver.manualGear, bike ? 0 : -1, kGearCount);

    // --- engine ---------------------------------------------------------
    m_starter = driver.ignition == Ignition::Start && !m_running
        && (manual() ? (m_gear == 0 || driver.clutch > .8)
                     : (driver.selector == Selector::P || driver.selector == Selector::N))
        && starterAllowed && runAllowed && m_voltage > 9.0;
    // An empty tank starves the engine like a closed injector: it stops, and cranks without starting.
    if (m_running && (!fuelEnable || !runAllowed || !ignitionOn || m_fuel <= 0.0))
        m_running = false;
    if (m_starter) {
        m_crankTime += dt;
        if (fuelEnable && m_fuel > 0.0 && m_crankTime > 0.6) {
            m_running = true;
            m_rpm = std::max(m_rpm, 500.0);
        }
    } else {
        m_crankTime = 0.0;
    }

    // Electronic throttle: the ECM's motor positions the plate whenever it has supply, engine
    // running or not (that is what the adaptation routine relies on).
    const double throttleTarget = ignitionOn ? std::clamp(throttleCmd, 0.0, 1.0) : 0.0;
    m_throttle = approach(m_throttle, throttleTarget, dt, 0.05);

    const double ratio = bike && m_gear > 0
        ? std::array<double, 7>{0.0, 3.0, 2.1, 1.65, 1.4, 1.2, 1.05}[static_cast<size_t>(m_gear)]
        : gearRatio(m_gear);
    // m_speed is signed (negative = rolling backwards). When the car rolls against the
    // engaged direction the converter slips and the engine is not dragged along.
    const double travel = m_gear < 0 ? -m_speed : m_speed;
    const double wheelRps = travel / (2.0 * std::numbers::pi * kWheelRadius);
    const double coupledRpm = std::max(0.0, wheelRps * 60.0 * ratio * finalDrive);

    if (m_running) {
        double target;
        if (ratio <= 0.0 || (manual() && clutchDrive < .1)) {
            target = idle + m_throttle * (redline - idle - 400.0);
        } else {
            // Torque converter: the engine can rev above the coupled speed at low road speed.
            const double stallRpm = idle + m_throttle * 1700.0;
            target = std::max(coupledRpm, stallRpm);
        }
        if (manual() && ratio > 0.0) {
            const double freeRpm = idle + m_throttle * (redline - idle - 400.0);
            target = freeRpm * (1.0 - clutchDrive) + coupledRpm * clutchDrive;
            if (clutchDrive > .92 && target < idle * .45 && m_rpm < idle * .65) {
                m_running = false; // releasing the clutch too quickly stalls the engine
                target = 0.0;
            }
        }
        m_rpm = approach(m_rpm, std::min(target, redline + 200.0), dt, 0.25);

        const double effThrottle = m_rpm > redline ? 0.0 : m_throttle; // rev limiter
        m_torque = effThrottle * (bike ? 65.0 * std::max(0.0, 1.0 - std::pow((m_rpm - 8000.0) / 10500.0, 2)) : maxTorque(m_rpm));
        if (m_rpm < 1100.0)
            m_torque += 30.0 * (1.0 - effThrottle);          // idle controller holds the engine up
        else
            m_torque -= 25.0 * (1.0 - effThrottle);          // engine braking
        if (misfireCylinder >= 1 && misfireCylinder <= 4 && m_torque > 0.0)
            m_torque *= 0.75;                                 // one of four cylinders does no work
    } else {
        m_rpm = approach(m_rpm, m_starter ? kCrankRpm : 0.0, dt, m_starter ? 0.1 : 0.3);
        if (m_rpm < 1.0)
            m_rpm = 0.0;
        m_torque = 0.0;
    }

    // --- fuel ----------------------------------------------------------------
    // Friction and pumping losses grow with engine speed; the useful work costs about 0.3 l/kWh.
    // On the overrun (closed throttle above 1300 rpm, in gear) the injectors are cut off.
    if (m_running) {
        const bool overrun = m_throttle < 0.02 && m_rpm > 1300.0 && ratio > 0.0;
        const double powerKw = std::max(0.0, m_torque) * m_rpm * 2.0 * std::numbers::pi / 60.0 / 1000.0;
        m_fuelRate = overrun ? 0.0 : 0.25 * m_rpm / idle + 0.30 * powerKw;
        m_fuel = std::max(0.0, m_fuel - m_fuelRate / 3600.0 * dt);
    } else {
        m_fuelRate = 0.0;
    }

    // --- combustion: firing order 1-3-4-2, one firing every half revolution ------------------
    static constexpr int kFiringOrder[4] = {1, 3, 4, 2};
    m_revs += m_rpm / 60.0 * dt;
    while (m_revs >= 0.5) {
        m_revs -= 0.5;
        if (!m_running)
            continue;
        const int cylinder = kFiringOrder[m_firingIndex];
        m_firingIndex = (m_firingIndex + 1) % 4;
        ++m_firings;
        if (cylinder == misfireCylinder)
            ++m_misfires[static_cast<size_t>(cylinder - 1)];
    }

    // --- mixture ------------------------------------------------------------------------
    m_air = m_running || m_starter ? profileAirGps(m_rpm, m_throttle) : 0.0;
    double lambdaRaw = 1.0;
    if (m_running && m_fuelRate <= 0.0)
        lambdaRaw = 4.0; // overrun fuel cut: pure air
    else if (m_running && mixtureControl && fuelMassGps > 0.0)
        lambdaRaw = (m_air + vacuumLeakGps) / (fuelMassGps * kInjectorFlow * 14.7);
    // Unburned charge from a misfiring cylinder carries its oxygen past the sensor: reads lean.
    if (m_running && misfireCylinder >= 1 && misfireCylinder <= 4)
        lambdaRaw *= 1.15;
    // Dead time first (shorter at higher engine speed), then the cell's own response.
    const double deadTime = 0.03 + 0.12 * idle / std::max(m_rpm, 400.0);
    const size_t delay = std::clamp<size_t>(static_cast<size_t>(deadTime / std::max(dt, 1e-4)), 1, m_exhaust.size() - 1);
    m_exhaust[m_exhaustIndex] = lambdaRaw;
    const double delayed = m_exhaust[(m_exhaustIndex + m_exhaust.size() - delay) % m_exhaust.size()];
    m_exhaustIndex = (m_exhaustIndex + 1) % m_exhaust.size();
    m_lambda = approach(m_lambda, delayed, dt, 0.06);

    // --- oil pressure ----------------------------------------------------------
    // The pump delivers with engine speed; hot oil is thinner and holds less pressure.
    double oilTarget = 0.0;
    if (m_running) {
        const double viscosity = std::clamp(1.3 - 0.004 * (m_coolant - 20.0), 0.9, 1.4);
        oilTarget = std::min(5.0, (0.8 + 0.75 * m_rpm / 1000.0) * viscosity);
        if (oilPumpFailed)
            oilTarget *= 0.08;
    }
    m_oilPressure = approach(m_oilPressure, oilTarget, dt, 0.2);

    // --- longitudinal dynamics -------------------------------------------
    m_brake = std::clamp(driver.brakePedal, 0.0, 1.0);
    m_parkBrake = !bike && driver.parkBrake;
    m_mu = surfaceMu(driver.surface);
    m_steering = std::clamp(driver.steering, bike ? -35.0 : -540.0, bike ? 35.0 : 540.0);
    // On a slippery road the driven wheels can only pass on what the tyres grip.
    const double traction = (bike ? .55 * mass * kGravity : kMaxTraction) * std::min(1.0, m_mu);
    double drive = ratio > 0.0 ? m_torque * ratio * finalDrive * kDrivelineEff / kWheelRadius * clutchDrive : 0.0;
    drive = std::clamp(drive, -traction, traction);
    if (m_gear < 0)
        drive = -drive; // reverse gear pushes the car backwards
    const double drag = 0.5 * kAirDensity * (bike ? .38 : kCdA) * m_speed * std::abs(m_speed);
    double v = m_speed + (drive - drag) / mass * dt;
    // Brakes per wheel: the front axle does 60 % of the work, each wheel grips mu x its load.
    // A wheel whose brake force exceeds the grip locks and slides at 80 % of it; the ABS
    // prevents that by lowering that wheel's pressure. On a dry road even a full pedal stays
    // below the grip, so nothing ever locks there.
    static constexpr double kShare[4] = {0.3, 0.3, 0.2, 0.2};
    double brakeForce = 0.0;
    for (size_t i = 0; i < 4; ++i) {
        if (bike && (i == 1 || i == 3)) { m_locked[i] = false; continue; }
        const double share = bike ? (i == 0 ? .65 : .35) : kShare[i];
        const double brake = bike && i == 2 ? std::clamp(driver.rearBrake, 0.0, 1.0) : m_brake;
        const double demand = brake * mass * kGravity * share * std::clamp(absPressure[i], 0.0, 1.0);
        const double grip = m_mu * mass * kGravity * share;
        if (std::abs(m_speed) < 0.5 || demand < 0.9 * grip)
            m_locked[i] = false;
        else if (demand > grip)
            m_locked[i] = true;
        brakeForce += m_locked[i] ? 0.8 * grip : demand;
    }
    // Rolling resistance and brakes always act against the motion and can only stop the
    // car, never push it the other way; at standstill they hold it against a weak drive.
    // The hand brake acts on the rear axle only: about a quarter of g.
    const double resistDv = (kRollCoeff * mass * kGravity + brakeForce + escBrakeDecel * mass
                                + (m_parkBrake ? 0.25 * mass * kGravity : 0.0))
        / mass * dt;
    if (v > 0.0)
        v = std::max(0.0, v - resistDv);
    else if (v < 0.0)
        v = std::min(0.0, v + resistDv);
    m_speed = v;
    if (!manual() && driver.selector == Selector::P && std::abs(m_speed) < 1.0)
        m_speed = 0.0; // parking pawl

    // --- lateral: a bicycle model, limited by grip -------------------------------------
    // The car turns as the front wheels point - unless they are locked (no side force) or the
    // corner needs more lateral grip than the road has: then it understeers.
    const double steerRad = roadWheelAngle() * std::numbers::pi / 180.0;
    double yaw = (m_locked[0] && m_locked[1]) ? 0.0 : m_speed / (bike ? 1.45 : kWheelbase) * std::tan(steerRad);
    const double lateralMax = 0.9 * m_mu * kGravity;
    if (std::abs(m_speed) > 0.5 && std::abs(m_speed * yaw) > lateralMax)
        yaw = std::copysign(lateralMax / std::abs(m_speed), yaw);
    m_yawRate = approach(m_yawRate, yaw * 180.0 / std::numbers::pi, dt, 0.15);
    const double yawRad = m_yawRate * std::numbers::pi / 180.0;
    for (size_t i = 0; i < 4; ++i) {
        // Left wheels (FL, RL) run on the inside of a left turn.
        const double corner = (i % 2 == 0 ? -1.0 : 1.0) * yawRad * (bike ? 0.0 : kTrack) / 2.0;
        const double rolling = std::max(0.0, std::abs(m_speed) + corner * (m_speed < 0.0 ? -1.0 : 1.0)) * 3.6;
        m_wheelKph[i] = bike && (i == 1 || i == 3) ? 0.0 : m_locked[i] ? approach(m_wheelKph[i], 0.0, dt, 0.03) : rolling;
    }

    // --- tyres: flexing warms them with speed; a puncture lets air out --------------
    for (size_t i = 0; i < 4; ++i) {
        m_tyreTemp[i] = approach(m_tyreTemp[i], kAmbientTemp + std::abs(m_speed) * 3.6 * 0.2, dt, 300.0);
        m_tyreCold[i] = std::max(0.0, m_tyreCold[i] - tyreLeakBarPerS[i] * dt);
    }

    // --- thermal ---------------------------------------------------------
    const double load = m_running ? m_throttle : 0.0;
    if (m_running) {
        const double target = coolingFailed ? 140.0 : 90.0 + 4.0 * load;
        m_coolant = approach(m_coolant, target, dt, coolingFailed ? 60.0 : 45.0);
        m_transTemp = approach(m_transTemp, 80.0 + 10.0 * load, dt, 90.0);
    } else {
        m_coolant = approach(m_coolant, kAmbientTemp, dt, 600.0);
        m_transTemp = approach(m_transTemp, kAmbientTemp, dt, 900.0);
    }

    // --- electrical ------------------------------------------------------
    const bool charging = m_running && !alternatorFailed;
    if (charging)
        m_restVoltage = std::min(12.6, m_restVoltage + 0.05 * dt);
    else if (ignitionOn)
        m_restVoltage = std::max(9.0, m_restVoltage - (alternatorFailed ? 0.06 : 0.0005) * dt);
    double target = charging ? 14.2 : m_restVoltage;
    if (m_starter)
        target -= 1.8;
    m_voltage = approach(m_voltage, target, dt, 0.15);
}

} // namespace ecusim
