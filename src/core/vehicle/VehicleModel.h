#pragma once

#include "vehicle/VehicleConfig.h"
#include "vehicle/VehicleParameters.h"

#include <QtGlobal>

#include <algorithm>

#include <array>
#include <cmath>
#include <optional>

namespace ecusim {

enum class Ignition { Off = 0, On = 1, Start = 2 };
enum class Selector { P = 0, R = 1, N = 2, D = 3 };

/// Everything the driver can touch. Written by the UI or by a scenario.
struct DriverInputs
{
    Ignition ignition = Ignition::Off;
    double throttlePedal = 0.0; ///< 0..1
    double brakePedal = 0.0;    ///< 0..1
    Selector selector = Selector::P;
    int headlamps = 0;          ///< 0 off, 1 parking, 2 low beam
    bool highBeam = false;
    bool turnLeft = false;
    bool turnRight = false;
    bool hazard = false;
    bool doorLock = false;
    std::array<bool, 4> doorAjar{};
    bool parkBrake = false;     ///< mechanical hand brake on the rear axle
    bool seatBelt = false;      ///< driver's belt buckled
    double steering = 0.0;      ///< steering wheel / handlebar angle in degrees, + = left (see steeringLockDeg)
    int surface = 0;            ///< road: 0 dry, 1 wet, 2 snow, 3 ice
    // --- manual gearbox (manual car, motorcycle) ---
    /// Pulled beyond this the clutch is open: gears can be changed, the clutch switch closes.
    static constexpr double kClutchDisengaged = 0.8;
    int manualGear = 0;         ///< -1 reverse (if fitted), 0 neutral, 1..6
    double clutch = 1.0;        ///< 0 engaged, 1 pedal / lever fully pulled (disengaged)
    // --- motorcycle rider controls ---
    double rearBrake = 0.0;     ///< rear brake pedal 0..1; brakePedal is then the front lever
    bool sideStand = true;      ///< side stand down
    bool engineStop = false;    ///< engine stop switch in STOP
    bool tippedOver = false;    ///< lying on its side (what the tip-over sensor sees)
};

/// The plant: a simple longitudinal model of the vehicle (VehicleParameters): a mid-size car
/// with a 6-speed automatic or manual gearbox, or a motorcycle with a sequential gearbox.
///
/// ECUs are the controllers. They read the plant through sensors and act on it through
/// the actuator members below (throttle, fuel, gear). Good enough to produce realistic
/// looking signals; not a drivetrain simulation.
class VehicleModel
{
public:
    explicit VehicleModel(const VehicleConfig &config = {});
    bool motorcycle() const { return m_config.motorcycle(); }
    bool manual() const { return m_config.manual(); }
    const VehicleParameters &params() const { return *m_params; }
    double tankLitres() const { return m_params->tankL; }
    double idleRpm() const { return m_params->idleRpm; }
    double redlineRpm() const { return m_params->redlineRpm; }
    bool starterAllowed = true; ///< ECM: starter interlock (motorcycle neutral / stand / clutch logic)
    bool starterSupplyAvailable = true; ///< resolved starter motor circuit
    bool fuelPumpAvailable = true;      ///< resolved fuel pump circuit (pressure decay simplified)
    bool alternatorOutputAvailable = true; ///< resolved alternator field and B-terminal output path
    /// Battery terminal voltage resolved by a fitted circuit with a battery model; replaces the
    /// generic charging/cranking voltage model when set.
    std::optional<double> circuitBatteryVoltage;
    /// Voltages at PCM charging-system terminals, measured against the PCM ground. Unset values
    /// mean the vehicle has no such circuit (or the terminal is floating).
    struct ChargingSignals
    {
        /// Which PCM inputs the vehicle's circuit wires; each enables only its own monitoring.
        bool eldWired = false, altLWired = false, altFWired = false, altCWired = false;
        std::optional<double> eld, altL, altF, altC;
        /// The ELD input as the PCM sees it: floating reads its 5 V pull-up.
        double eldVolts() const { return eld.value_or(5.0); }
    } chargingSignals;
    /// Engine oil pressure switch input at the PCM, when the vehicle's circuit wires it.
    bool oilSwitchWired = false;
    std::optional<double> oilSwitchVolts;
    /// PCM power outputs read back by the PCM, when the vehicle's circuit wires them: the
    /// electronic throttle power input, the throttle actuator current and the exhaust sensor
    /// heater drivers. Unset values mean no such circuit (or a floating terminal).
    struct PcmPowerInputs
    {
        bool etcsWired = false, afHeaterWired = false, ho2sHeaterWired = false;
        std::optional<double> etcsPower;            ///< ETCS power input against the PCM ground
        std::optional<double> driveA, returnA;      ///< current delivered and returned through the driver
        std::optional<double> afHeater, ho2sHeater; ///< heater driver terminals against the PCM ground
        bool afHeaterSupplied = true, ho2sHeaterSupplied = true; ///< latest current check while the heaters were commanded on
        bool ignitionCoilsWired = false;
        /// Primary current through each cylinder's ignition coil, last checked while the coils were driven.
        std::array<bool, 4> coilSupplied{true, true, true, true};
    } pcmPower;
    /// The throttle actuator receives drive current. Without it the plate's return springs hold
    /// it at the default position (an estimated 6 % opening): a fast idle that ignores the pedal.
    bool throttleActuatorAvailable = true;
    static constexpr double kThrottleDefault = 0.06;
    bool runAllowed = true;     ///< ECM: run interlock (motorcycle engine stop / stand / tip-over)
    static constexpr double kAmbientTemp = 20.0;
    // Reference values of the car (VehicleParameters::of() has those of every kind).
    static constexpr double kIdleRpm = kCarParameters.idleRpm;
    static constexpr int kGearCount = 6;
    static constexpr double kTankLitres = kCarParameters.tankL;
    static constexpr double kPlacardBar = kCarParameters.placardBar; ///< cold inflation pressure on the door sticker
    static constexpr double kSteeringRatio = kCarParameters.steeringRatio;
    static constexpr double kWheelbase = kCarParameters.wheelbaseM; ///< m
    static constexpr double kTrack = kCarParameters.trackM;         ///< m
    /// Tyre-road friction coefficient: dry 1.1, wet 0.7, snow 0.3, ice 0.12.
    static double surfaceMu(int surface);
    static constexpr double kStartFuelLitres = kCarParameters.startFuelL;
    /// The injectors deliver 3 % less than the ECM's calculation (part tolerance): the closed
    /// loop corrects it, and the long-term trim learns it.
    static constexpr double kInjectorFlow = 0.97;

    // --- actuators (written by ECUs) ---
    double throttleCmd = 0.0; ///< ECM: throttle plate command 0..1
    bool fuelEnable = false;  ///< ECM: injection + ignition enabled
    int gearCmd = 1;          ///< TCM: forward gear 1..6 used while the selector is in D

    // --- plant faults ---
    bool alternatorFailed = false;
    bool coolingFailed = false;
    bool bulbLowLeftOpen = false;
    // --- chassis actuators (written by the ABS / ESC unit) ---
    std::array<double, 4> absPressure{1.0, 1.0, 1.0, 1.0}; ///< brake pressure per wheel, 1 = what the pedal asks
    double escBrakeDecel = 0.0; ///< m/s^2: ESC brakes single wheels to bring the car back on its line
    double sasMountOffset = 0.0; ///< deg: steering wheel re-centred at a wheel alignment, sensor not

    // --- engine OBD pack: closed-loop fuelling (written by the ECM when fitted) ---
    bool mixtureControl = false; ///< the ECM meters the fuel itself (otherwise lambda stays 1)
    double fuelMassGps = 0.0;    ///< injected fuel, g/s

    bool oilPumpFailed = false;        ///< worn pump / oil level far too low
    double vacuumLeakGps = 0.0;        ///< unmetered air entering behind the air flow meter
    int misfireCylinder = 0;           ///< 1..4: that cylinder does not fire, 0 = none
    /// The cylinder (1..4) burns its charge: no misfire fault, and current through its wired coil.
    bool cylinderFires(int cylinder) const
    {
        return cylinder != misfireCylinder && pcmPower.coilSupplied[static_cast<size_t>(cylinder - 1)];
    }
    int firingCylinders() const;
    /// Fewer firing cylinders than this cannot keep the engine turning (an estimate).
    static constexpr int kMinFiringCylinders = 2;
    std::array<double, 4> tyreLeakBarPerS{}; ///< slow puncture per tyre FL, FR, RL, RR

    // --- restraints (airbag system) ---
    std::array<double, 2> squibOhms{2.2, 2.3}; ///< driver, passenger airbag igniter circuit
    std::array<bool, 2> airbagFired{};         ///< a fired squib is an open circuit
    bool beltSwitchOpen = false;               ///< wiring fault at the driver's buckle
    double squibResistance(int i) const { return airbagFired[static_cast<size_t>(i)] ? 1e6 : squibOhms[static_cast<size_t>(i)]; }
    /// Frontal impact: the car stops dead; the airbag module sees the delta-v.
    void crash();
    int crashCount() const { return m_crashCount; }
    double crashDeltaV() const { return m_crashDeltaV; }
    bool parkBrakeSwitchStuck = false; ///< switch reports "applied" whatever the lever does

    void step(double dt, const DriverInputs &driver);

    // --- true physical state (sensors sample these) ---
    /// Road speed, always positive (what a speedometer shows).
    double speedKph() const { return std::abs(m_speed) * 3.6; }
    /// Signed velocity: negative while rolling backwards.
    double velocityKph() const { return m_speed * 3.6; }
    /// Passive wheel speed sensors measure the magnitude only, not the direction.
    /// Speed of one wheel's circumference: differs from the road speed in corners (inner wheels
    /// slower), when locked (0) and with a soft tyre (a smaller radius turns faster).
    double wheelSpeedKph(int wheel) const;
    bool wheelLocked(int wheel) const { return m_locked[static_cast<size_t>(wheel)]; }
    double yawRate() const { return m_yawRate; }                    ///< deg/s, + = turning left
    double roadWheelAngle() const { return m_steering / m_params->steeringRatio; } ///< deg
    double steeringWheelAngle() const { return m_steering; }
    double mu() const { return m_mu; }
    /// Tyre pressure (gauge, bar) at the current tyre temperature; and the same at 20 degC.
    double tyrePressure(int wheel) const;
    double tyrePressureCold(int wheel) const { return m_tyreCold[static_cast<size_t>(wheel)]; }
    double tyreTemp(int wheel) const { return m_tyreTemp[static_cast<size_t>(wheel)]; }
    void setTyrePressureCold(int wheel, double bar);
    double engineRpm() const { return m_rpm; }
    bool engineRunning() const { return m_running; }
    bool starterEngaged() const { return m_starter; }
    double engineTorque() const { return m_torque; }
    double throttlePos() const { return m_throttle; } ///< 0..1
    double coolantTemp() const { return m_coolant; }
    /// Intake air: ambient plus an estimated quarter of the engine's warm-up (under-bonnet heat).
    double intakeAirTemp() const { return kAmbientTemp + 0.25 * std::max(0.0, m_coolant - kAmbientTemp); }
    /// Manifold absolute pressure, kPa: barometric with the engine stopped; with it turning an
    /// estimated 30 % of barometric at a closed throttle, rising linearly to barometric when open.
    double manifoldPressureKpa() const
    {
        return m_running || m_starter ? kBarometricKpa * (0.30 + 0.70 * std::clamp(m_throttle, 0.0, 1.0)) : kBarometricKpa;
    }
    static constexpr double kBarometricKpa = 101.3;
    /// Radiator outlet coolant: close to ambient while the thermostat is shut, about 10 K below the
    /// engine once it opens near 80 degC (estimated thermostat behaviour).
    double radiatorOutletTemp() const
    {
        const double open = std::clamp((m_coolant - 76.0) / 8.0, 0.0, 1.0);
        const double shut = kAmbientTemp + 0.15 * std::max(0.0, m_coolant - kAmbientTemp);
        return shut + open * (m_coolant - 10.0 - shut);
    }
    double transTemp() const { return m_transTemp; }
    double batteryVoltage() const { return m_voltage; }
    double brakePressureBar() const { return m_brake * 150.0; }
    bool parkBrakeApplied() const { return m_parkBrake; }
    double fuelLevel() const { return m_fuel; }          ///< litres in the tank
    double fuelRateLph() const { return m_fuelRate; }    ///< what the injectors deliver, l/h
    double oilPressureBar() const { return m_oilPressure; }
    /// Air through the intake, as the air flow meter sees it (without any leak behind it), g/s.
    double airMassGps() const { return m_air; }
    /// Exhaust lambda at the upstream oxygen sensor (lagged by the gas transport).
    double lambda() const { return m_lambda; }
    /// Narrowband O2 sensor output for the current exhaust: 0.1 V lean ... 0.9 V rich.
    double o2SensorVolts() const;
    /// Combustion events since start, and misfires per cylinder (1..4). The ECM derives these
    /// from the crankshaft tooth timing; the simulator hands over the result.
    quint64 firingEvents() const { return m_firings; }
    quint64 misfires(int cylinder) const;
    /// What the engine draws at this speed and throttle: displacement x volumetric efficiency.
    double expectedAirGps(double rpm, double throttle01) const;
    /// Gear the transmission is mechanically in: 0 = no drive, 1..6, -1 = reverse.
    int engagedGear() const { return m_gear; }

    void setCoolantTemp(double t) { m_coolant = t; }
    void setTransTemp(double t) { m_transTemp = t; }
    void setFuelLevel(double litres);

    double gearRatio(int gear) const;
    /// Vehicle speed that corresponds to an engine speed in a given gear (locked converter).
    double speedKphFor(double rpm, int gear) const;
    /// Engine torque at full throttle for this kind's engine, Nm.
    double maxTorque(double rpm) const;

private:
    VehicleConfig m_config;
    const VehicleParameters *m_params;
    double m_speed = 0.0; ///< m/s, signed
    double m_rpm = 0.0;
    double m_torque = 0.0;
    double m_throttle = 0.0;
    double m_brake = 0.0;
    double m_coolant = kAmbientTemp;
    double m_transTemp = kAmbientTemp;
    double m_fuel;
    double m_fuelRate = 0.0;
    double m_oilPressure = 0.0;
    double m_air = 0.0;
    double m_lambda = 1.0;
    /// Exhaust transport: the gas needs 60..150 ms from the valves to the sensor (1 ms samples).
    std::array<double, 400> m_exhaust{};
    size_t m_exhaustIndex = 0;
    double m_revs = 0.0;
    int m_firingIndex = 0;
    quint64 m_firings = 0;
    std::array<quint64, 4> m_misfires{};
    std::array<double, 4> m_wheelKph{};
    std::array<bool, 4> m_locked{};
    double m_yawRate = 0.0;
    double m_steering = 0.0;
    double m_mu = 1.1;
    int m_crashCount = 0;
    double m_crashDeltaV = 0.0;
    std::array<double, 4> m_tyreCold{};
    std::array<double, 4> m_tyreTemp{kAmbientTemp, kAmbientTemp, kAmbientTemp, kAmbientTemp};
    bool m_parkBrake = false;
    double m_voltage = 12.6;
    double m_restVoltage = 12.6;
    double m_crankTime = 0.0;
    int m_gear = 0;
    bool m_running = false;
    bool m_starter = false;
};

} // namespace ecusim
