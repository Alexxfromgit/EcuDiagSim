#pragma once

#include "sensors/Sensor.h"

#include <QJsonObject>
#include <QVariantMap>

#include <functional>
#include <optional>
#include <vector>

namespace ecusim {

/// Bounded DC resistor network solved by nodal analysis.
///
/// Branch kinds: wire, switch (driven by a named control), fuse (latches open on overload),
/// relay (contact closes while its coil load carries the pickup current, or while a coil
/// source is active; optionally normally closed), load, and source. A source is a controlled
/// EMF behind its resistance, open while inactive. A "rectifier" source conducts only forward;
/// any source may be limited to maxA, where it becomes a constant-current source. Its EMF
/// may drop to a low value while a sensed voltage is low (a regulator control input), track a
/// branch current linearly (a sensor output) or follow a drive level set by the simulation (an
/// averaged PWM output). Those dynamic values use the previous solution.
///
/// Sensor elements follow a plant value: a thermistor load against its PCM pull-up, the two
/// halves of a potentiometer track, or an active sensor output (a source). The simulation sets
/// each sensor's nominal pin voltage; the element is sized so a healthy circuit reproduces it,
/// and wiring faults (open supply or return, shorts, a shared reference) then move the reading
/// at the PCM as physics dictates. The "sensors" section names each sensor's PCM input.
///
/// The battery is either an ideal reference at the supplied voltage or, with a "battery"
/// section, an EMF behind its internal resistance, so load and charging currents move its
/// terminal voltage. Floating nodes have no voltage reading. Resistances, pickup currents and
/// fuse clearing are estimates.
/// A trouble code that the profile assigns to one of the engine controller's circuit monitors.
/// Monitors whose code is manufacturer-specific have no built-in code: a profile that wires the
/// signal such a monitor reads names the code and its title in "dtcs".
struct ProfileDtc
{
    quint32 code = 0;
    QString title;
};

class ElectricalCircuit
{
public:
    static constexpr int kMaxNodes = 128;
    static constexpr int kMaxBranches = 192;
    /// The monitors a profile assigns codes to, each with the signal it reads, and the shared
    /// code rules (resources/vehicle-profiles/dtc-rules.json, also read by the packager).
    static const QHash<QString, QString> &dtcMonitors();
    static bool validDtcCode(const QString &code);
    static bool validate(const QJsonObject &json, const std::function<bool(const QJsonObject &)> &evidence,
        QString *error);
    explicit ElectricalCircuit(const QJsonObject &definition = {});
    bool fitted() const { return !m_branches.isEmpty(); }
    /// batteryV is the ideal battery voltage, or the battery EMF when the circuit models its
    /// internal resistance. A depleted internal battery accepts charge only.
    void step(qint64 nowMs, double batteryV, const QHash<QString, bool> &controls, bool batteryDepleted = false);
    bool setFault(const QString &id, const Fault &fault);
    void repair(const QString &id);
    void repairAll();
    bool contains(const QString &id) const { return m_branchIndex.contains(id); }
    QList<FaultType> faultTypes(const QString &id) const;
    QStringList blownFuses() const;
    /// Every node and branch, for display. Cached until the circuit next changes.
    QVariantMap snapshot() const;
    /// One branch as it appears in snapshot(); empty for an unknown ID.
    QVariantMap branchSnapshot(const QString &id) const;
    /// The battery entry of snapshot(); empty without an internal battery.
    QVariantMap batterySnapshot() const;
    std::optional<double> voltage(const QString &positive, const QString &negative = QStringLiteral("ground")) const;
    bool supplied(const QString &consumer) const;
    bool controlActive(const QString &control) const { return m_controls.value(control); }
    bool hasConsumer(const QString &consumer) const { return m_definition.value("consumers").toObject().contains(consumer); }
    /// A component failure can open a load independently of faults injected into its branch.
    void setLoadOpen(const QString &consumer, bool open);
    bool loadOpen(const QString &consumer) const;
    /// A named signal input (for example a PCM terminal) measured between its two nodes.
    std::optional<double> signal(const QString &name) const;
    /// Sensors wired through the circuit, and the voltage at each one's PCM input.
    QStringList sensorIds() const { return m_sensorIds; }
    std::optional<double> sensorSignal(const QString &sensor) const;
    /// Nominal pin voltages of the plant sensors; picked up at the next solve.
    void setSensorTargets(const QHash<QString, double> &volts) { m_sensorTargets = volts; }
    /// Drive levels (0..1) by control name: a source whose control has a level delivers that
    /// fraction of its EMF (an averaged PWM output). Picked up at the next solve.
    void setLevels(const QHash<QString, double> &levels) { m_levels = levels; }
    /// Sensor ids, signal inputs and consumer bindings a circuit may name.
    static const QStringList &knownSensors();
    static const QStringList &knownSignals();
    static const QStringList &knownConsumers();
    bool internalBattery() const { return m_batteryOhms > 0; }
    /// Battery terminal voltage and current leaving the positive post (negative while charging).
    std::optional<double> batteryTerminalV() const { return voltage(QStringLiteral("battery")); }
    std::optional<double> batteryCurrentA() const;
    double batteryCapacityAh() const { return m_capacityAh; }
    double batteryInitialSoc() const { return m_initialSoc; }
    double branchCurrent(const QString &id) const;
    /// Current through a consumer's bound branch (delivered current for a source), if bound and solved.
    std::optional<double> consumerCurrentA(const QString &consumer) const;
    int primeMs() const { return m_primeMs; }
    /// The code the profile assigns to a monitor; nullopt if it assigns none.
    std::optional<ProfileDtc> dtc(const QString &monitor) const;
    /// The title of a profile-assigned code; empty for any other code.
    QString dtcTitle(quint32 code) const;
    const QJsonObject &definition() const { return m_definition; }

private:
    struct Branch {
        QString id, name, kind, control, sensor, role;
        int from = 0, to = 0, coil = -1, track = -1, senseP = -1, senseN = -1, pullup = -1;
        int supplyP = -1, supplyN = -1;
        double inputConductance = 0; ///< equivalent load drawn by a powered source
        double sensorOhms = 0; ///< a sensor load's current resistance (0: use ohms)
        // Kind and sensor role, resolved once: the solve loop runs every 10 ms.
        bool isSwitch = false, isFuse = false, isRelay = false, isLoad = false, isSource = false;
        bool roleOutput = false, roleThermistor = false, roleUpper = false;
        double ohms = 1, ratingA = 0, pullInA = .07, currentA = 0, volts = 0, emf = 0;
        double lowVolts = 0, belowV = 0, fullScaleA = 1, atZeroV = 0, atFullV = 0, maxA = 0;
        /// For a source: closed = conducting; active = energised and commanded (a relay whose
        /// coil is a source follows this); limited = held at maxA.
        bool closed = true, blown = false, normallyClosed = false, active = false, limited = false, rectifier = false;
        bool loadOpen = false;
        Fault fault;
    };
    int consumerBranch(const QString &consumer) const;
    QHash<QString, ProfileDtc> m_dtcs;
    double resistance(const Branch &branch) const;
    bool updateEmfs(bool force);
    QVariantMap branchState(int index) const;
    void solve(double batteryV);
    QJsonObject m_definition;
    QStringList m_nodes;
    QHash<QString, int> m_nodeIndex, m_branchIndex;
    QList<Branch> m_branches;
    QList<std::optional<double>> m_volts;
    QHash<QString, bool> m_controls;
    QHash<QString, double> m_sensorTargets, m_levels;
    std::vector<std::vector<double>> m_conductance, m_system; ///< solve work buffers
    std::vector<double> m_injected;
    std::vector<std::vector<int>> m_links; ///< the nodes each node is linked to in m_conductance
    QHash<QByteArray, QList<int>> m_orders; ///< elimination order by island structure
    /// Named measurement points and consumer bindings, resolved to node and branch indices once.
    struct Pair { int positive = -1, negative = -1; };
    struct Consumer { Pair nodes; int load = -1; double minimumV = 0, minimumA = 0; };
    QHash<QString, Pair> m_signals, m_sensorInputs;
    QHash<QString, Consumer> m_consumers;
    QStringList m_sensorIds;
    std::optional<double> voltage(const Pair &pair) const;
    qint64 m_lastMs = -100;
    int m_primeMs = 2000;
    double m_batteryOhms = 0, m_capacityAh = 0, m_initialSoc = 1, m_batteryEmf = 0;
    bool m_batteryDepleted = false, m_batteryConducting = false;
    bool m_dirty = true;
    mutable QVariantMap m_snapshot;
    mutable bool m_snapshotValid = false;
};

} // namespace ecusim
