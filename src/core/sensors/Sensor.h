#pragma once

#include <QList>
#include <QHash>
#include <QJsonObject>
#include <QPointF>
#include <QString>

#include "vehicle/VehicleConfig.h"

#include <array>
#include <random>

namespace ecusim {

class VehicleModel;
struct DriverInputs;
struct VehicleParameters;

/// All fault kinds the simulator can inject. The first block applies to sensors,
/// the second to other components (actuators, ECUs, the bus).
enum class FaultType {
    None,
    // sensors
    Stuck,          ///< output frozen (p1 = value, or the value at injection time if not given)
    Offset,         ///< physical value + p1
    Gain,           ///< physical value * p1
    Noise,          ///< gaussian noise, sigma = p1
    OpenCircuit,    ///< broken wire / unplugged connector
    ShortToGround,
    ShortToBattery,
    Intermittent,   ///< loose contact: open for p2 (0..1) of every p1 ms
    Erratic,        ///< random values across the whole range
    // components
    Resistance,     ///< added series resistance, p1 ohms (electrical graph only)
    Failure,        ///< generic "component broken"
    PowerLoss,      ///< ECU without supply
    BusOff,         ///< ECU powered but its CAN controller is off the bus
    FrozenCounter,  ///< E2E alive counter no longer increments
    BadChecksum,    ///< E2E checksum wrong
    BusShort,       ///< CAN wiring fault, no communication at all
    Unconfigured,   ///< part replaced: coding or adaptation missing until done with the scan tool
    Misfire,        ///< ignition fault: cylinder p1 (1..4) does not fire
    Leak,           ///< slow puncture: tyre p1 (1 FL, 2 FR, 3 RL, 4 RR) loses air
};

QString faultTypeName(FaultType type);       ///< stable identifier, e.g. "open"
QString faultTypeLabel(FaultType type);      ///< for the UI, e.g. "Open circuit"
FaultType faultTypeFromName(const QString &name);

struct Fault
{
    FaultType type = FaultType::None;
    double p1 = 0.0;
    double p2 = 0.0;
    bool hasP1 = false;
};

enum class CircuitState { Ok, Open, ShortGround, ShortBattery };

/// A sensor between the plant and an ECU input pin.
///
/// Analog sensors (thermistors, potentiometers) are modelled as a voltage on a 5 V ADC:
/// the ECU sees a voltage and converts it back to a physical value. That is why an open
/// circuit on an NTC temperature sensor reads as -40 degC (pull-up drives the pin to 5 V)
/// and a short to ground as +150 degC.
/// Digital sensors (wheel speed, crankshaft) deliver a frequency; with a circuit fault the
/// ECU simply sees no pulses, but can detect the electrical state of the line.
class Sensor
{
public:
    struct Config
    {
        QString id;
        QString name;
        QString unit;
        QString ecu;
        double physMin = 0.0;
        double physMax = 100.0;
        double voltsAtMin = 0.5;
        double voltsAtMax = 4.5;
        double openVolts = 5.0; ///< what the ADC reads with the sensor unplugged
        bool digital = false;
        QString shortName;      ///< for tables, e.g. "Wheel FL"
        QString label;          ///< tag on the vehicle drawing, e.g. "WSS"
        bool fitted = true;     ///< false: optional equipment that this vehicle does not have
        /// Optional characteristic, (physical, volts) points with rising physical values; it
        /// replaces the linear voltsAtMin..voltsAtMax map.
        QList<QPointF> curve{};
        /// Read through a vehicle circuit: the ECU pin voltage comes from the wiring, and
        /// wiring faults are injected on the circuit branches instead of the sensor.
        bool wired = false;
        static constexpr double kDefaultLowVolts = 0.08;
        static constexpr double kDefaultHighVolts = 4.92;
        /// A wired sensor input is out of range at or below lowVolts or at or above highVolts.
        double lowVolts = kDefaultLowVolts;
        double highVolts = kDefaultHighVolts;
    };

    Sensor() = default;
    explicit Sensor(Config config);

    const Config &config() const { return m_config; }
    void update(double trueValue, qint64 nowMs);

    double trueValue() const { return m_true; }
    double value() const { return m_value; }     ///< as measured by the ECU
    /// Extrapolates at either end of an analog characteristic for track correlation checks.
    double unclampedValue() const { return toPhysical(m_voltage, false); }
    double voltage() const { return m_voltage; } ///< at the ECU pin (analog sensors)
    CircuitState circuit() const { return m_circuit; }

    /// The voltage the wiring delivers to the ECU pin (wired sensors), replacing the nominal one.
    /// A digital sensor's pulses arrive only while that voltage (the pulse train's average) lies
    /// inside its range limits; otherwise the line is open or shorted and the ECU sees none.
    void setCircuitVoltage(double volts);
    /// What a healthy circuit would deliver: the characteristic applied to the (faulted) value.
    double nominalVoltage() const { return m_nominal; }

    void setFault(const Fault &fault);
    void clearFault() { setFault({}); }
    const Fault &fault() const { return m_fault; }

    double toVoltage(double phys) const;
    double toPhysical(double volts, bool clamp = true) const;

private:
    Config m_config;
    Fault m_fault;
    double m_true = 0.0;
    double m_value = 0.0;
    double m_voltage = 0.0;
    double m_nominal = 0.0;
    double m_stuckValue = 0.0;
    double m_erraticValue = 0.0;
    bool m_stuckCaptured = false;
    CircuitState m_circuit = CircuitState::Ok;
    std::mt19937 m_rng{12345};
};

/// A tyre pressure sensor on the valve: battery powered, sends its ID, pressure and temperature
/// by radio. Only with Equipment::Tpms.
struct TpmsSensor
{
    quint32 factoryId = 0;   ///< the ID of the sensor fitted at the factory
    quint32 id = 0;          ///< the ID it transmits (another one after a replacement)
    quint32 installedId = 0; ///< the configured sensor on this wheel: what a repair puts back
    bool dead = false;       ///< flat battery: silent
};

/// The sensors fitted to the virtual vehicle.
struct SensorSet
{
    SensorSet();

    std::array<Sensor, 4> wss; ///< wheel speed FL, FR, RL, RR (ABS)
    Sensor ect;                ///< engine coolant temperature (ECM)
    Sensor ect2;               ///< radiator outlet coolant temperature (ECM; only when a circuit wires it)
    Sensor tps;                ///< throttle position (ECM); track A where the body has two
    Sensor ckp;                ///< crankshaft position / engine speed (ECM)
    Sensor tft;                ///< transmission fluid temperature (TCM)
    /// Gearbox position sensor on a manual gearbox: -1 reverse, 0 neutral, 1..6 (ECM).
    Sensor gearPos;
    Sensor eop;                ///< engine oil pressure (ECM)
    Sensor fls;                ///< fuel level sender, float potentiometer in the tank (ECM)
    // engine OBD pack (fitted only with Equipment::EngineObd)
    Sensor maf;                ///< mass air flow (ECM)
    Sensor o2;                 ///< upstream oxygen sensor, bank 1 sensor 1 (ECM)
    // stability control (fitted only with Equipment::Esc)
    Sensor sas;                ///< steering angle sensor in the column (ABS/ESC)
    Sensor yaw;                ///< yaw rate sensor under the centre console (ABS/ESC)
    // fitted only when a vehicle circuit wires them (a sourced profile)
    Sensor iat;                ///< intake air temperature (ECM)
    Sensor map;                ///< manifold absolute pressure (ECM)
    Sensor tpsB;               ///< throttle position track B (ECM)
    Sensor appA;               ///< accelerator pedal position track A (ECM)
    Sensor appB;               ///< accelerator pedal position track B (ECM)
    Sensor cmpA;               ///< camshaft position sensor A (intake, VTC) (ECM)
    Sensor cmpB;               ///< camshaft position sensor B (exhaust) (ECM)
    Sensor ks;                 ///< knock sensor: activity while the engine turns (ECM)
    // motorcycle rider interlock switches (fitted only on a motorcycle), 0 = off, 1 = active
    Sensor stand;              ///< side stand switch: 1 = stand down (ECM)
    Sensor clutchSwitch;       ///< clutch lever switch: 1 = lever pulled (ECM)
    Sensor stopSwitch;         ///< engine stop switch: 1 = STOP (ECM)
    Sensor tilt;               ///< tip-over sensor: 1 = lying on its side (ECM)
    /// Adapts the sensor set to the simulation kind: ranges from VehicleParameters, no fluid
    /// temperature sensor without an automatic gearbox, a gear position sensor with a manual
    /// one, two wheels and rider switches on a motorcycle.
    void fitKind(VehicleKind kind);
    void fitParameters(const VehicleParameters &parameters);
    bool riderControls() const { return stand.config().fitted; }
    void fitEsc(bool fitted);
    /// Marks the sensors a vehicle circuit wires (its "sensors" section): fitted, read through
    /// the circuit, with an optional characteristic. This includes a wired MAF without the engine
    /// OBD pack: the physical meter drives its circuit, while P0102/P0103 still need the pack.
    void fitCircuit(const QJsonObject &sensors);
    /// A vehicle that reads oil pressure through a switch has no oil pressure sensor.
    void fitOilPressureSensor(bool fitted);
    /// The sensor behind a circuit sensor id ("ect", "tps_b", ...), fitted or not.
    Sensor *circuitSensor(const QString &id);
    std::array<TpmsSensor, 4> tpms{{{0x1A2B3C11, 0x1A2B3C11, 0x1A2B3C11}, {0x1A2B3C22, 0x1A2B3C22, 0x1A2B3C22},
        {0x1A2B3C33, 0x1A2B3C33, 0x1A2B3C33}, {0x1A2B3C44, 0x1A2B3C44, 0x1A2B3C44}}}; ///< FL, FR, RL, RR

    /// Marks the engine OBD pack sensors fitted or not; unfitted sensors are left out of all().
    void fitEngineObd(bool fitted);

    void update(const VehicleModel &vehicle, const DriverInputs &driver, qint64 nowMs);
    QList<Sensor *> all();
    Sensor *byId(const QString &id);
};

} // namespace ecusim
