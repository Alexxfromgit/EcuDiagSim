#pragma once

#include "vehicle/VehicleConfig.h"

#include <array>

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
    double finalDrive;             ///< everything between gearbox output and wheel
    double drivelineEff;

    // --- engine (inline four-cylinder in every kind) ---
    double displacementL;
    double idleRpm;
    double idleHoldRpm;            ///< below this the idle controller adds torque
    double idleHoldTorqueNm;
    double engineBrakeNm;          ///< drag torque with a closed throttle above idleHoldRpm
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
};

/// The original sedan: 1.5 t, 2.0 l, six-speed automatic. Every existing test and lesson is
/// tuned to these values; a manual car shares them and only swaps the gearbox control.
inline constexpr VehicleParameters kCarParameters{
    .massKg = 1500.0, .wheelRadiusM = 0.31, .cdA = 0.65, .rollCoeff = 0.012, .drivenAxleShare = 0.55,
    .wheelbaseM = 2.7, .trackM = 1.55, .steeringRatio = 15.0, .steeringLockDeg = 540.0,
    .wheelFitted = {true, true, true, true}, .brakeShare = {0.3, 0.3, 0.2, 0.2},
    .separateRearBrake = false, .parkBrake = true, .placardBar = 2.4,
    .ratios = {0.0, 4.17, 2.34, 1.52, 1.14, 0.87, 0.69}, .reverseRatio = 3.40, .finalDrive = 3.2,
    .drivelineEff = 0.9,
    .displacementL = 2.0, .idleRpm = 800.0, .idleHoldRpm = 1100.0, .idleHoldTorqueNm = 30.0,
    .engineBrakeNm = 25.0, .redlineRpm = 6200.0, .crankRpm = 250.0, .peakTorqueNm = 260.0,
    .peakTorqueRpm = 3800.0, .torqueSpanRpm = 5200.0, .ckpMaxRpm = 8000.0,
    .tankL = 55.0, .startFuelL = 40.0, .lowFuelL = 7.0};

/// A generic middleweight sport motorcycle: 650 cc inline four, six-speed sequential gearbox
/// with chain drive (final drive = primary x secondary reduction), no reverse, 15 l tank.
inline constexpr VehicleParameters kMotorcycleParameters{
    .massKg = 285.0, .wheelRadiusM = 0.31, .cdA = 0.38, .rollCoeff = 0.015, .drivenAxleShare = 0.55,
    .wheelbaseM = 1.45, .trackM = 0.0, .steeringRatio = 1.0, .steeringLockDeg = 35.0,
    .wheelFitted = {true, false, true, false}, .brakeShare = {0.65, 0.0, 0.35, 0.0},
    .separateRearBrake = true, .parkBrake = false, .placardBar = 2.5,
    .ratios = {0.0, 2.73, 1.94, 1.55, 1.30, 1.13, 0.96}, .reverseRatio = 0.0, .finalDrive = 4.7,
    .drivelineEff = 0.92,
    .displacementL = 0.649, .idleRpm = 1300.0, .idleHoldRpm = 1600.0, .idleHoldTorqueNm = 8.0,
    .engineBrakeNm = 7.0, .redlineRpm = 12000.0, .crankRpm = 300.0, .peakTorqueNm = 64.0,
    .peakTorqueRpm = 8500.0, .torqueSpanRpm = 11000.0, .ckpMaxRpm = 15000.0,
    .tankL = 15.0, .startFuelL = 12.0, .lowFuelL = 3.0, .gearCount = 6, .lengthM = 2.1};

inline const VehicleParameters &VehicleParameters::of(VehicleKind kind)
{
    return kind == VehicleKind::Motorcycle ? kMotorcycleParameters : kCarParameters;
}

} // namespace ecusim
