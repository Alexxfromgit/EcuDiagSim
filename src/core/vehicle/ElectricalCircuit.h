#pragma once

#include "sensors/Sensor.h"

#include <QJsonObject>
#include <QVariantMap>

#include <functional>
#include <optional>

namespace ecusim {

/// Bounded DC resistor network. Relay coils and contacts are separate branches. Floating
/// nodes have no voltage reading. Resistances, pickup currents and fuse clearing are estimates.
class ElectricalCircuit
{
public:
    static bool validate(const QJsonObject &json, const std::function<bool(const QJsonObject &)> &evidence,
        QString *error);
    explicit ElectricalCircuit(const QJsonObject &definition = {});
    bool fitted() const { return !m_branches.isEmpty(); }
    void step(qint64 nowMs, double batteryV, const QHash<QString, bool> &controls);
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
    std::optional<double> voltage(const QString &positive, const QString &negative = QStringLiteral("ground")) const;
    bool supplied(const QString &consumer) const;
    int primeMs() const { return m_primeMs; }
    const QJsonObject &definition() const { return m_definition; }

private:
    struct Branch {
        QString id, name, kind, control;
        int from = 0, to = 0, coil = -1;
        double ohms = 1, ratingA = 0, pullInA = .07, currentA = 0;
        bool closed = true, blown = false;
        Fault fault;
    };
    double resistance(const Branch &branch) const;
    QVariantMap branchState(int index) const;
    void solve(double batteryV);
    QJsonObject m_definition;
    QStringList m_nodes;
    QHash<QString, int> m_nodeIndex, m_branchIndex;
    QList<Branch> m_branches;
    QList<std::optional<double>> m_volts;
    QHash<QString, bool> m_controls;
    qint64 m_lastMs = -100;
    int m_primeMs = 2000;
    bool m_dirty = true;
    mutable QVariantMap m_snapshot;
    mutable bool m_snapshotValid = false;
};

} // namespace ecusim
