#include "vehicle/ElectricalCircuit.h"

#include <QByteArray>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace ecusim {
namespace {
bool number(const QJsonValue &v, double low, double high)
{
    return v.isDouble() && std::isfinite(v.toDouble()) && v.toDouble() >= low && v.toDouble() <= high;
}
bool keys(const QJsonObject &o, const QSet<QString> &allowed)
{
    for (auto it = o.begin(); it != o.end(); ++it)
        if (!allowed.contains(it.key())) return false;
    return true;
}
bool label(const QJsonValue &v)
{
    // Characters (code points), as the packager and the schema count them, not UTF-16 units.
    if (!v.isString() || v.toString().trimmed().isEmpty() || QStringView(v.toString()).toUcs4().size() > 200) return false;
    for (auto c : v.toString()) if (c.unicode() < 32) return false;
    return true;
}
}

bool ElectricalCircuit::validate(const QJsonObject &json,
    const std::function<bool(const QJsonObject &)> &evidence, QString *error)
{
    const auto fail = [&](const QString &s) { if (error) *error = s; return false; };
    if (!keys(json, {"nodes", "branches", "consumers", "primeMs", "evidence", "shortReturn"})
        || !json.value("nodes").isObject() || !json.value("branches").isArray()
        || !json.value("consumers").isObject() || !number(json.value("primeMs"), 0, 10000)
        || std::floor(json.value("primeMs").toDouble()) != json.value("primeMs").toDouble()
        || !evidence(json.value("evidence").toObject())) return fail(QStringLiteral("Invalid electrical definition."));
    const auto nodes = json.value("nodes").toObject();
    // \A...\z, not ^...$: '$' would also match before a trailing newline.
    static const QRegularExpression id(QRegularExpression::anchoredPattern(QStringLiteral("[a-z][a-z0-9_]{0,63}")));
    if (nodes.size() < 2 || nodes.size() > 48 || !nodes.contains("battery") || !nodes.contains("ground"))
        return fail(QStringLiteral("Circuit needs battery/ground and at most 48 nodes."));
    for (auto it = nodes.begin(); it != nodes.end(); ++it)
        if (!id.match(it.key()).hasMatch() || !label(it.value())) return fail(QStringLiteral("Invalid circuit node."));
    if (json.contains("shortReturn")) {
        const auto node = json.value("shortReturn").toString();
        if (node == "battery" || !nodes.contains(node))
            return fail(QStringLiteral("Invalid circuit short return."));
    }
    const auto branches = json.value("branches").toArray();
    if (branches.isEmpty() || branches.size() > 96) return fail(QStringLiteral("Circuit needs 1-96 branches."));
    QHash<QString, QString> kinds;
    const QSet<QString> controls{"always", "ignition", "start", "park_neutral", "pump"};
    for (const auto &value : branches) {
        const auto b = value.toObject();
        const QString bid = b.value("id").toString(), kind = b.value("kind").toString();
        if (!keys(b, {"id", "name", "from", "to", "kind", "ohms", "control", "coil", "pullInA", "ratingA", "evidence"})
            || !id.match(bid).hasMatch() || !bid.startsWith("el_") || kinds.contains(bid)
            || !label(b.value("name")) || !nodes.contains(b.value("from").toString())
            || !nodes.contains(b.value("to").toString()) || b.value("from") == b.value("to")
            || !QSet<QString>{"wire", "switch", "fuse", "relay", "load"}.contains(kind)
            || !number(b.value("ohms"), .001, 1e6) || !evidence(b.value("evidence").toObject()))
            return fail(QStringLiteral("Invalid circuit branch: ") + bid);
        if ((kind == "switch" ? !controls.contains(b.value("control").toString()) : b.contains("control"))
            || (kind == "fuse" ? !number(b.value("ratingA"), .1, 500) : b.contains("ratingA"))
            || (kind == "relay" ? !b.value("coil").isString() || !number(b.value("pullInA"), .001, 20)
                                : b.contains("coil") || b.contains("pullInA")))
            return fail(QStringLiteral("Invalid circuit control or rating: ") + bid);
        kinds.insert(bid, kind);
    }
    for (const auto &value : branches) {
        const auto b = value.toObject();
        if (b.value("kind") == "relay" && kinds.value(b.value("coil").toString()) != "load")
            return fail(QStringLiteral("Relay coil must reference a load branch."));
    }
    const auto consumers = json.value("consumers").toObject();
    if (consumers.isEmpty()) return fail(QStringLiteral("Circuit needs consumers."));
    for (auto it = consumers.begin(); it != consumers.end(); ++it) {
        const auto c = it.value().toObject();
        if (!QSet<QString>{"ECM", "TCM", "starter", "fuel_pump"}.contains(it.key())
            || !keys(c, {"positive", "negative", "minimumV", "load", "minimumA"}) || c.size() != 5
            || !nodes.contains(c.value("positive").toString())
            || !nodes.contains(c.value("negative").toString()) || c.value("positive") == c.value("negative")
            || !number(c.value("minimumV"), 1, 16) || !number(c.value("minimumA"), .001, 500)
            || kinds.value(c.value("load").toString()) != "load") return fail(QStringLiteral("Invalid electrical consumer."));
        for (const auto &value : branches) {
            const auto b = value.toObject();
            if (b.value("id") == c.value("load") && (b.value("from") != c.value("positive") || b.value("to") != c.value("negative")))
                return fail(QStringLiteral("Consumer terminals must match its load branch."));
        }
    }
    return true;
}

ElectricalCircuit::ElectricalCircuit(const QJsonObject &definition) : m_definition(definition)
{
    const auto nodes = definition.value("nodes").toObject();
    for (auto it = nodes.begin(); it != nodes.end(); ++it) { m_nodeIndex.insert(it.key(), static_cast<int>(m_nodes.size())); m_nodes.append(it.key()); }
    m_volts.resize(m_nodes.size());
    for (const auto &value : definition.value("branches").toArray()) {
        const auto b = value.toObject();
        Branch branch;
        branch.id = b.value("id").toString(); branch.name = b.value("name").toString(); branch.kind = b.value("kind").toString();
        branch.from = m_nodeIndex.value(b.value("from").toString()); branch.to = m_nodeIndex.value(b.value("to").toString());
        branch.ohms = b.value("ohms").toDouble(); branch.ratingA = b.value("ratingA").toDouble();
        branch.control = b.value("control").toString(); branch.pullInA = b.value("pullInA").toDouble(.07);
        branch.closed = branch.kind != "relay";
        m_branchIndex.insert(branch.id, static_cast<int>(m_branches.size())); m_branches.append(branch);
    }
    const auto branches = definition.value("branches").toArray();
    for (int i = 0; i < m_branches.size(); ++i)
        if (m_branches[i].kind == "relay") m_branches[i].coil = m_branchIndex.value(branches.at(i).toObject().value("coil").toString());
    m_primeMs = definition.value("primeMs").toInt(2000);
}

double ElectricalCircuit::resistance(const Branch &b) const
{
    if (!b.closed || b.blown || b.fault.type == FaultType::OpenCircuit) return 0;
    return b.ohms + (b.fault.type == FaultType::Resistance ? (b.fault.hasP1 ? b.fault.p1 : 1.0) : 0.0);
}

void ElectricalCircuit::solve(double batteryV)
{
    // Work per connected island. An island attached only to a source still has a known
    // potential; an isolated island remains floating, with no artificial grounding resistor.
    const int count = static_cast<int>(m_nodes.size()), battery = m_nodeIndex.value("battery"), ground = m_nodeIndex.value("ground");
    const int shortReturn = m_nodeIndex.value(m_definition.value("shortReturn").toString(), ground);
    std::vector<std::vector<double>> g(static_cast<size_t>(count), std::vector<double>(static_cast<size_t>(count), 0));
    const auto link = [&](int a, int b, double conductance) {
        g[a][a] += conductance; g[b][b] += conductance; g[a][b] -= conductance; g[b][a] -= conductance;
    };
    for (const auto &b : m_branches) {
        const double r = resistance(b);
        if (r > 0) link(b.from, b.to, 1.0 / r);
        if (b.fault.type == FaultType::ShortToGround) link(b.to, shortReturn, 100.0); // estimated 10 mOhm fault
    }
    m_volts.fill(std::nullopt); m_volts[battery] = batteryV; m_volts[ground] = 0;
    QSet<int> seen;
    for (int root = 0; root < count; ++root) {
        if (seen.contains(root)) continue;
        QList<int> island{root}; seen.insert(root);
        for (int p = 0; p < island.size(); ++p)
            for (int next = 0; next < count; ++next)
                if (next != island[p] && g[island[p]][next] != 0 && !seen.contains(next)) { seen.insert(next); island.append(next); }
        if (!island.contains(battery) && !island.contains(ground)) continue;
        QList<int> unknown;
        for (int node : island) if (node != battery && node != ground) unknown.append(node);
        const int n = static_cast<int>(unknown.size());
        std::vector<std::vector<double>> a(static_cast<size_t>(n), std::vector<double>(static_cast<size_t>(n + 1), 0));
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) a[i][j] = g[unknown[i]][unknown[j]];
            a[i][n] = -g[unknown[i]][battery] * batteryV;
        }
        bool valid = true;
        for (int col = 0; col < n; ++col) {
            int pivot = col;
            for (int row = col + 1; row < n; ++row) if (std::abs(a[row][col]) > std::abs(a[pivot][col])) pivot = row;
            if (std::abs(a[pivot][col]) < 1e-12) { valid = false; break; }
            std::swap(a[pivot], a[col]);
            const double divisor = a[col][col];
            for (int j = col; j <= n; ++j) a[col][j] /= divisor;
            for (int row = 0; row < n; ++row) if (row != col) {
                const double factor = a[row][col];
                for (int j = col; j <= n; ++j) a[row][j] -= factor * a[col][j];
            }
        }
        if (valid) for (int i = 0; i < n; ++i) m_volts[unknown[i]] = a[i][n];
    }
    for (auto &b : m_branches) {
        const double r = resistance(b);
        b.currentA = r > 0 && m_volts[b.from] && m_volts[b.to] ? (*m_volts[b.from] - *m_volts[b.to]) / r : 0;
    }
}

void ElectricalCircuit::step(qint64 nowMs, double batteryV, const QHash<QString, bool> &controls)
{
    if (!fitted() || (!m_dirty && controls == m_controls && nowMs - m_lastMs < 10)) return;
    m_snapshotValid = false;
    m_controls = controls; m_lastMs = nowMs; m_dirty = false;
    for (auto &b : m_branches) if (b.kind == "switch") b.closed = b.control == "always" || controls.value(b.control);
    QList<Branch *> relays;
    QByteArray relayState;
    for (auto &b : m_branches) {
        if (b.kind != "relay") continue;
        relays.append(&b);
        relayState.append(b.closed);
    }
    QSet<qsizetype> heldOpen;
    QList<QByteArray> history;
    const auto maxPasses = std::max<qsizetype>(32, 2 * relays.size());
    const auto applyRelayState = [&] {
        for (qsizetype i = 0; i < relays.size(); ++i)
            relays[i]->closed = relayState[i] != 0;
    };

    // Each trip isolates a fuse. Each repeated cycle holds one of its changing contacts
    // open for this step, then lets the rest of the circuit settle again.
    for (;;) {
        solve(batteryV);
        auto next = relayState;
        for (qsizetype i = 0; i < relays.size(); ++i) {
            const auto &relay = *relays[i];
            next[i] = !heldOpen.contains(i) && std::abs(m_branches[relay.coil].currentA) >= relay.pullInA;
        }
        if (next != relayState) {
            history.append(relayState);
            const auto cycleStart = history.indexOf(next);
            if (cycleStart >= 0 || history.size() >= maxPasses) {
                const auto &first = cycleStart >= 0 ? history[cycleStart] : relayState;
                const auto &second = cycleStart >= 0 ? history[cycleStart + 1] : next;
                qsizetype changing = 0;
                while (first[changing] == second[changing]) ++changing;
                heldOpen.insert(changing);
                next[changing] = 0;
                history.clear();
            }
            relayState = next;
            applyRelayState();
            continue;
        }
        // Simplified selective clearing: highest multiple of twice the rating first.
        // This is explicitly not an OEM time/current fuse curve.
        int trip = -1; double multiple = 1;
        for (int i = 0; i < m_branches.size(); ++i) {
            const auto &b = m_branches[i];
            if (b.kind == "fuse" && !b.blown && std::abs(b.currentA) / (2 * b.ratingA) > multiple) {
                trip = i; multiple = std::abs(b.currentA) / (2 * b.ratingA);
            }
        }
        if (trip < 0) break;
        m_branches[trip].blown = true;
        history.clear();
        heldOpen.clear();
    }
}

QList<FaultType> ElectricalCircuit::faultTypes(const QString &id) const
{
    if (!contains(id)) return {};
    const auto &b = m_branches.at(m_branchIndex.value(id));
    QList<FaultType> types{FaultType::OpenCircuit, FaultType::Resistance};
    if (b.kind != "load" && m_nodes[b.to] != "ground" && m_nodes[b.to] != "battery") types.append(FaultType::ShortToGround);
    return types;
}
bool ElectricalCircuit::setFault(const QString &id, const Fault &fault)
{
    if (!contains(id) || (fault.type != FaultType::None && !faultTypes(id).contains(fault.type))) return false;
    m_snapshotValid = false;
    if (fault.type == FaultType::Resistance && fault.hasP1 && (!std::isfinite(fault.p1) || fault.p1 < 0 || fault.p1 > 1e6)) return false;
    m_branches[m_branchIndex.value(id)].fault = fault; m_dirty = true; return true;
}
void ElectricalCircuit::repair(const QString &id)
{
    if (contains(id)) { auto &b = m_branches[m_branchIndex.value(id)]; b.fault = {}; b.blown = false; m_dirty = true; m_snapshotValid = false; }
}
void ElectricalCircuit::repairAll() { for (auto &b : m_branches) { b.fault = {}; b.blown = false; } m_dirty = true; m_snapshotValid = false; }
QStringList ElectricalCircuit::blownFuses() const
{
    QStringList ids; for (const auto &b : m_branches) if (b.blown) ids.append(b.id); return ids;
}
std::optional<double> ElectricalCircuit::voltage(const QString &positive, const QString &negative) const
{
    if (!m_nodeIndex.contains(positive) || !m_nodeIndex.contains(negative)) return {};
    const auto a = m_volts.at(m_nodeIndex.value(positive)), b = m_volts.at(m_nodeIndex.value(negative));
    return a && b ? std::optional<double>(*a - *b) : std::nullopt;
}
bool ElectricalCircuit::supplied(const QString &consumer) const
{
    const auto c = m_definition.value("consumers").toObject().value(consumer).toObject();
    if (c.isEmpty()) return true; // no binding: preserve the original simulation
    const auto v = voltage(c.value("positive").toString(), c.value("negative").toString());
    const auto &load = m_branches.at(m_branchIndex.value(c.value("load").toString()));
    return v && *v >= c.value("minimumV").toDouble() && std::abs(load.currentA) >= c.value("minimumA").toDouble();
}
QVariantMap ElectricalCircuit::branchState(int i) const
{
    const auto &b = m_branches[i];
    const auto drop = voltage(m_nodes[b.from], m_nodes[b.to]);
    return QVariantMap{{"id", b.id}, {"name", b.name}, {"kind", b.kind}, {"from", m_nodes[b.from]}, {"to", m_nodes[b.to]},
        {"currentA", b.currentA}, {"dropV", drop ? QVariant(*drop) : QVariant()}, {"known", drop.has_value()},
        {"closed", resistance(b) > 0}, {"blown", b.blown}, {"ratingA", b.ratingA},
        {"faulted", b.blown || b.fault.type != FaultType::None},
        {"evidence", m_definition.value("branches").toArray().at(i).toObject().value("evidence").toObject().toVariantMap()}};
}

QVariantMap ElectricalCircuit::branchSnapshot(const QString &id) const
{
    const auto it = m_branchIndex.constFind(id);
    return it == m_branchIndex.cend() ? QVariantMap() : branchState(*it);
}

QVariantMap ElectricalCircuit::snapshot() const
{
    if (m_snapshotValid)
        return m_snapshot;
    QVariantList nodes, branches;
    const auto labels = m_definition.value("nodes").toObject();
    for (int i = 0; i < m_nodes.size(); ++i) nodes.append(QVariantMap{{"id", m_nodes[i]}, {"name", labels.value(m_nodes[i]).toString()},
        {"voltage", m_volts[i] ? QVariant(*m_volts[i]) : QVariant()}, {"known", m_volts[i].has_value()}});
    for (int i = 0; i < m_branches.size(); ++i)
        branches.append(branchState(i));
    m_snapshot = {{"fitted", fitted()}, {"nodes", nodes}, {"branches", branches}};
    m_snapshotValid = true;
    return m_snapshot;
}
} // namespace ecusim
