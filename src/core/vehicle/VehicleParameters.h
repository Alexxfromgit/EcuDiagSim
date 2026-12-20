#pragma once

#include "vehicle/VehicleConfig.h"

#include <algorithm>
#include <array>
#include <numbers>

namespace ecusim {

/// Physical parameters of one built-in simulation kind. These are illustrative training values
/// for a generic vehicle of that class, not data of any manufacturer's model. The plant, the
/// sensors and the control units read them instead of branching on the vehicle kind.
struct VehicleParameters
{
    // --- body and road ---
    double massKg;                 ///< kerb mass, for a motorcycle including the rider
    double wheelRadiusM;
    double cdA;                    ///< drag coefficient x frontal area, m^2
    double rollCoeff;
    double drivenAxleShare;        ///< share of the weight on the driven wheels: the traction limit
    double wheelbaseM;
    double trackM;                 ///< 0 for a single-track vehicle: inner and outer wheel are the same
    double steeringRatio;          ///< steering wheel / handlebar angle per road wheel angle
    double steeringLockDeg;        ///< steering input limit, + and -
    std::array<bool, 4> wheelFitted;   ///< FL, FR, RL, RR; a motorcycle uses FL = front, RL = rear
    std::array<double, 4> brakeShare;  ///< share of the brake force per wheel
    bool separateRearBrake;        ///< rear wheel braked by its own pedal (DriverInputs::rearBrake)
    bool parkBrake;                ///< mechanical hand brake fitted
    double placardBar;             ///< cold tyre inflation pressure

    // --- drivetrain ---
    std::array<double, 7> ratios;  ///< index 1..6 forward gears; index 0 unused
    double reverseRatio;           ///< 0: no reverse gear
    bool sequentialGearbox;        ///< one gear per lever stroke in the order 1-N-2-3-4-5-6
    double finalDrive;             ///< everything between gearbox output and wheel
    double drivelineEff;

    // --- engine (inline four-cylinder in every kind) ---
    double displacementL;
    double idleRpm;
    double idleHoldRpm;            ///< below this the idle controller adds torque
    double idleHoldTorqueNm;
    double engineBrakeNm;          ///< drag torque with a closed throttle above idleHoldRpm
    double fuelCutRpm;             ///< overrun fuel cut-off above this speed (closed throttle, in gear)
    double redlineRpm;
    double crankRpm;
    double peakTorqueNm;
    double peakTorqueRpm;
    double torqueSpanRpm;          ///< torque falls to zero this far from the peak (parabola)
    double ckpMaxRpm;              ///< crankshaft sensor measuring range

    // --- fuel ---
    double tankL;
    double startFuelL;
    double lowFuelL;               ///< cluster low fuel warning threshold

    int gearCount = 6;             ///< number of usable forward ratios
    double lengthM = 4.6;          ///< exterior length for model normalization

    static const VehicleParameters &of(VehicleKind kind);
    bool operator==(const VehicleParameters &) const = default;
};

/// How far the rev limiter lets the engine overshoot the redline before it cuts the throttle.
inline constexpr double kRevLimiterOvershootRpm = 200.0;

/// Air mass flow of the four-stroke engine: one displacement every two revolutions, air at
/// 1.2 g/l, 85 % filling; the throttle plate sets the manifold pressure (the closed plate still
/// lets idle air through). The plant, the ECM's speed-density model and the MAF fitting share it.
constexpr double engineAirGps(const VehicleParameters &p, double rpm, double throttle01)
{
    const double throttle = throttle01 < 0.0 ? 0.0 : throttle01 > 1.0 ? 1.0 : throttle01;
    return rpm / 120.0 * p.displacementL * 1.2 * 0.85 * (0.16 + 0.84 * throttle);
}

/// The most air the engine can draw: wide open at the rev limiter.
constexpr double maxEngineAirGps(const VehicleParameters &p)
{
    return engineAirGps(p, p.redlineRpm + kRevLimiterOvershootRpm, 1.0);
}

/// Full-load torque at an engine speed: a parabola around the peak (VehicleModel::maxTorque).
constexpr double engineTorqueNm(const VehicleParameters &p, double rpm)
{
    const double x = (rpm - p.peakTorqueRpm) / p.torqueSpanRpm;
    return std::max(0.0, p.peakTorqueNm * (1.0 - x * x));
}

/// Fuel consumption of the running engine: friction and pumping losses grow with engine speed,
/// the useful work costs about 0.3 l/kWh. The plant and the profile limits share it.
constexpr double engineFuelRateLph(const VehicleParameters &p, double rpm, double torqueNm)
{
    const double powerKw = std::max(0.0, torqueNm) * rpm * 2.0 * std::numbers::pi / 60.0 / 1000.0;
    return 0.25 * rpm / p.idleRpm + 0.30 * powerKw;
}

/// The most fuel the engine can burn: full load at every speed up to the rev limiter (above the
/// redline the limiter closes the throttle), with the idle controller's torque at low speed.
constexpr double maxEngineFuelRateLph(const VehicleParameters &p)
{
    double most = 0.0;
    for (double rpm = 0.0; rpm <= p.redlineRpm + kRevLimiterOvershootRpm; rpm += 1.0) {
        double torque = rpm > p.redlineRpm ? 0.0 : engineTorqueNm(p, rpm);
        if (rpm < p.idleHoldRpm)
            torque = std::max(torque, p.idleHoldTorqueNm);
        most = std::max(most, engineFuelRateLph(p, rpm, torque));
    }
    return most;
}

/// Road speed in the tallest gear at the rev limiter: the most the vehicle can reach under power,
/// forwards or backwards. That is the top forward gear, or the reverse gear if it is taller.
constexpr double maxGearedSpeedKph(const VehicleParameters &p)
{
    double tallest = p.ratios[static_cast<size_t>(p.gearCount)];
    if (p.reverseRatio > 0.0)
        tallest = std::min(tallest, p.reverseRatio);
    // Divide separately: a positive but tiny reverse ratio can underflow when multiplied.
    return (p.redlineRpm + kRevLimiterOvershootRpm) / 60.0 / p.finalDrive / tallest * 2.0 * std::numbers::pi * p.wheelRadiusM * 3.6;
}

/// Limits a profile must keep so healthy readings fit their sensors and CAN signals (with margin):
/// the wheel speed sensors measure up to 400 km/h (WheelSpeed_* carry 409.5), and CAN FuelRate
/// carries 655.35 l/h. scripts/vehicle_profile.py applies the same limits.
inline constexpr double kMaxProfileSpeedKph = 380.0;
inline constexpr double kMaxProfileFuelLph = 640.0;

/// The MAF range is fitted this far above the engine's maximum air flow. A profile may demand at
/// most kMaxProfileAirGps, so the fitted range stays within the 655.35 g/s that OBD PID 0x10 and
/// CAN AirMassFlow can carry. scripts/vehicle_profile.py applies the same limit.
inline constexpr double kMafHeadroom = 1.25;
inline constexpr double kMaxProfileAirGps = 500.0;

/// The original sedan: 1.5 t, 2.0 l, six-speed automatic. Every existing test and lesson is
/// tuned to these values; a manual car shares them and only swaps the gearbox control.
inline constexpr VehicleParameters kCarParameters{
    .massKg = 1500.0, .wheelRadiusM = 0.31, .cdA = 0.65, .rollCoeff = 0.012, .drivenAxleShare = 0.55,
    .wheelbaseM = 2.7, .trackM = 1.55, .steeringRatio = 15.0, .steeringLockDeg = 540.0,
    .wheelFitted = {true, true, true, true}, .brakeShare = {0.3, 0.3, 0.2, 0.2},
    .separateRearBrake = false, .parkBrake = true, .placardBar = 2.4,
    .ratios = {0.0, 4.17, 2.34, 1.52, 1.14, 0.87, 0.69}, .reverseRatio = 3.40, .sequentialGearbox = false, .finalDrive = 3.2,
    .drivelineEff = 0.9,
    .displacementL = 2.0, .idleRpm = 800.0, .idleHoldRpm = 1100.0, .idleHoldTorqueNm = 30.0,
    .engineBrakeNm = 25.0, .fuelCutRpm = 1300.0, .redlineRpm = 6200.0, .crankRpm = 250.0, .peakTorqueNm = 260.0,
    .peakTorqueRpm = 3800.0, .torqueSpanRpm = 5200.0, .ckpMaxRpm = 8000.0,
    .tankL = 55.0, .startFuelL = 40.0, .lowFuelL = 7.0};

/// A generic middleweight sport motorcycle: 650 cc inline four, six-speed sequential gearbox
/// with chain drive (final drive = primary x secondary reduction), no reverse, 15 l tank.
inline constexpr VehicleParameters kMotorcycleParameters{
    .massKg = 285.0, .wheelRadiusM = 0.31, .cdA = 0.38, .rollCoeff = 0.015, .drivenAxleShare = 0.55,
    .wheelbaseM = 1.45, .trackM = 0.0, .steeringRatio = 1.0, .steeringLockDeg = 35.0,
    .wheelFitted = {true, false, true, false}, .brakeShare = {0.65, 0.0, 0.35, 0.0},
    .separateRearBrake = true, .parkBrake = false, .placardBar = 2.5,
    .ratios = {0.0, 2.73, 1.94, 1.55, 1.30, 1.13, 0.96}, .reverseRatio = 0.0, .sequentialGearbox = true, .finalDrive = 4.7,
    .drivelineEff = 0.92,
    .displacementL = 0.649, .idleRpm = 1300.0, .idleHoldRpm = 1600.0, .idleHoldTorqueNm = 8.0,
    .engineBrakeNm = 7.0, .fuelCutRpm = 1900.0, .redlineRpm = 12000.0, .crankRpm = 300.0, .peakTorqueNm = 64.0,
    .peakTorqueRpm = 8500.0, .torqueSpanRpm = 11000.0, .ckpMaxRpm = 15000.0,
    .tankL = 15.0, .startFuelL = 12.0, .lowFuelL = 3.0, .gearCount = 6, .lengthM = 2.1};

/// A shift the gearbox can make in one go. The selection range itself (reverse fitted, 0..6) is
/// checked by the caller. A sequential gearbox moves one position per lever stroke in the order
/// 1-N-2-3-4-5-6: neutral sits between first and second, so 1->2 and 2->1 are single strokes too.
/// A fitted reverse gear on a sequential gearbox is engaged separately, from neutral.
constexpr bool shiftReachable(const VehicleParameters &p, int from, int to)
{
    if (!p.sequentialGearbox || from == to)
        return true;
    if (from < 0 || to < 0)
        return p.reverseRatio > 0.0 && (from == 0 || to == 0);
    const auto position = [](int gear) { return gear == 1 ? 0 : gear == 0 ? 1 : gear; };
    const int step = position(to) - position(from);
    return step == 1 || step == -1 || (from >= 1 && from <= 2 && to >= 1 && to <= 2);
}

inline const VehicleParameters &VehicleParameters::of(VehicleKind kind)
{
    return kind == VehicleKind::Motorcycle ? kMotorcycleParameters : kCarParameters;
}

} // namespace ecusim
