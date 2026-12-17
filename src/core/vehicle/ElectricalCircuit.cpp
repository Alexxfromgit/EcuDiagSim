#include "vehicle/ElectricalCircuit.h"
#include "diag/DtcCatalog.h"
#include "diag/DtcManager.h"

#include <QFile>
#include <QJsonDocument>

#include <QByteArray>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

static void initializeCircuitResources()
{
    Q_INIT_RESOURCE(ecusim_data);
}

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
bool nodePair(const QJsonValue &v, const QJsonObject &nodes, const QSet<QString> &extra = {})
{
    const auto o = v.toObject();
    QSet<QString> allowed{"positive", "negative"};
    allowed.unite(extra);
    return v.isObject() && keys(o, allowed) && o.size() == allowed.size()
        && nodes.contains(o.value("positive").toString()) && nodes.contains(o.value("negative").toString())
        && o.value("positive") != o.value("negative");
}
const QJsonObject &dtcRules()
{
    static const QJsonObject rules = [] {
        initializeCircuitResources();
        QFile file(QStringLiteral(":/ecusim/vehicle-profiles/dtc-rules.json"));
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
    }();
    return rules;
}
} // namespace

const QHash<QString, QString> &ElectricalCircuit::dtcMonitors()
{
    static const QHash<QString, QString> monitors = [] {
        QHash<QString, QString> result;
        const auto object = dtcRules().value("monitors").toObject();
        for (auto it = object.begin(); it != object.end(); ++it) result.insert(it.key(), it.value().toString());
        return result;
    }();
    return monitors;
}

bool ElectricalCircuit::validDtcCode(const QString &code)
{
    // Manufacturer-controlled powertrain codes (SAE J2012) that the application does not use itself.
    static const QRegularExpression pattern(QRegularExpression::anchoredPattern(dtcRules().value("pattern").toString()));
    return pattern.isValid() && !dtcRules().value("pattern").toString().isEmpty() && pattern.match(code).hasMatch()
        && !dtcRules().value("reserved").toArray().contains(code) && dtcDescription(dtcFromString(code)).isEmpty();
}

bool ElectricalCircuit::validate(const QJsonObject &json,
    const std::function<bool(const QJsonObject &)> &evidence, QString *error)
{
    const auto fail = [&](const QString &s) { if (error) *error = s; return false; };
    if (!keys(json, {"nodes", "branches", "consumers", "primeMs", "evidence", "battery", "signals", "shortReturn", "dtcs"})
        || !json.value("nodes").isObject() || !json.value("branches").isArray()
        || !json.value("consumers").isObject() || !number(json.value("primeMs"), 0, 10000)
        || std::floor(json.value("primeMs").toDouble()) != json.value("primeMs").toDouble()
        || !evidence(json.value("evidence").toObject())) return fail(QStringLiteral("Invalid electrical definition."));
    const auto nodes = json.value("nodes").toObject();
    // Anchored without "$", which would also accept a trailing newline.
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
    if (json.contains("battery")) {
        const auto b = json.value("battery").toObject();
        if (!json.value("battery").isObject() || !keys(b, {"ohms", "capacityAh", "initialSoc", "evidence"}) || b.size() != 4
            || !number(b.value("ohms"), .001, 1) || !number(b.value("capacityAh"), 1, 300)
            || !number(b.value("initialSoc"), .05, 1) || !evidence(b.value("evidence").toObject()))
            return fail(QStringLiteral("Invalid battery model."));
    }
    if (json.contains("signals")) {
        const auto inputs = json.value("signals").toObject();
        if (!json.value("signals").isObject() || inputs.isEmpty())
            return fail(QStringLiteral("Invalid circuit signals."));
        for (auto it = inputs.begin(); it != inputs.end(); ++it)
            if (!QSet<QString>{"eld", "alt_l", "alt_f", "alt_c"}.contains(it.key()) || !nodePair(it.value(), nodes))
                return fail(QStringLiteral("Invalid circuit signal: ") + it.key());
    }
    const auto dtcs = json.value("dtcs").toObject();
    if (json.contains("dtcs")) {
        if (!json.value("dtcs").isObject() || dtcs.isEmpty()) return fail(QStringLiteral("Invalid circuit DTCs."));
        QSet<QString> codes;
        for (auto it = dtcs.begin(); it != dtcs.end(); ++it) {
            const auto d = it.value().toObject();
            const QString code = d.value("code").toString();
            if (!dtcMonitors().contains(it.key()) || !it.value().isObject() || !keys(d, {"code", "title", "evidence"})
                || d.size() != 3 || !label(d.value("title")) || !evidence(d.value("evidence").toObject()))
                return fail(QStringLiteral("Invalid circuit DTC: ") + it.key());
            if (!d.value("code").isString() || !validDtcCode(code) || codes.contains(code))
                return fail(QStringLiteral("DTC codes must be unique manufacturer-controlled codes the application does not use: ") + it.key());
            codes.insert(code);
        }
    }
    // A wired signal enables its monitors, which then need their codes.
    const auto wiredSignals = json.value("signals").toObject();
    auto monitors = dtcMonitors().keys();
    std::sort(monitors.begin(), monitors.end());
    for (const auto &monitor : monitors)
        if (wiredSignals.contains(dtcMonitors().value(monitor)) && !dtcs.contains(monitor))
            return fail(QStringLiteral("The %1 signal needs a code for the %2 monitor in dtcs.")
                            .arg(dtcMonitors().value(monitor), monitor));
    const auto branches = json.value("branches").toArray();
    if (branches.isEmpty() || branches.size() > 96) return fail(QStringLiteral("Circuit needs 1-96 branches."));
    QHash<QString, QString> kinds;
    const QSet<QString> controls{"always", "ignition", "start", "park_neutral", "pump", "alternator",
                                 "parking", "low_beam", "high_beam"};
    for (const auto &value : branches) {
        const auto b = value.toObject();
        const QString bid = b.value("id").toString(), kind = b.value("kind").toString();
        if (!keys(b, {"id", "name", "from", "to", "kind", "ohms", "volts", "control", "coil", "pullInA", "ratingA",
                      "normallyClosed", "lowVolts", "lowSense", "track", "maxA", "rectifier", "evidence"})
            || !id.match(bid).hasMatch() || !bid.startsWith("el_") || kinds.contains(bid)
            || !label(b.value("name")) || !nodes.contains(b.value("from").toString())
            || !nodes.contains(b.value("to").toString()) || b.value("from") == b.value("to")
            || !QSet<QString>{"wire", "switch", "fuse", "relay", "load", "source"}.contains(kind)
            || !number(b.value("ohms"), .001, 1e6) || !evidence(b.value("evidence").toObject()))
            return fail(QStringLiteral("Invalid circuit branch: ") + bid);
        // A source may be gated by a coil (for example an alternator field input); a relay must be.
        const bool gated = b.contains("coil") || b.contains("pullInA");
        const bool low = b.contains("lowVolts") || b.contains("lowSense");
        if ((kind == "switch" || kind == "source" ? !controls.contains(b.value("control").toString()) : b.contains("control"))
            || (kind == "fuse" ? !number(b.value("ratingA"), .1, 500) : b.contains("ratingA"))
            || (kind == "source" ? !number(b.value("volts"), .1, 60) : b.contains("volts"))
            || (b.contains("maxA") && (kind != "source" || !number(b.value("maxA"), .1, 2000)))
            || (b.contains("rectifier") && (kind != "source" || !b.value("rectifier").isBool()))
            || ((kind == "relay" || (kind == "source" && gated))
                    ? !b.value("coil").isString() || !number(b.value("pullInA"), .001, 20) : gated)
            || (kind == "relay" ? b.contains("normallyClosed") && !b.value("normallyClosed").isBool() : b.contains("normallyClosed"))
            || (kind == "source" && low
                    ? !number(b.value("lowVolts"), .1, 60) || !nodePair(b.value("lowSense"), nodes, {"belowV"})
                        || !number(b.value("lowSense").toObject().value("belowV"), 0, 60)
                    : low)
            || (b.contains("track") && (kind != "source" || !b.value("track").isObject()
                    || !keys(b.value("track").toObject(), {"branch", "fullScaleA", "atZeroV", "atFullV"})
                    || b.value("track").toObject().size() != 4
                    || !number(b.value("track").toObject().value("fullScaleA"), .1, 1000)
                    || !number(b.value("track").toObject().value("atZeroV"), 0, 60)
                    || !number(b.value("track").toObject().value("atFullV"), 0, 60))))
            return fail(QStringLiteral("Invalid circuit control or rating: ") + bid);
        kinds.insert(bid, kind);
    }
    for (const auto &value : branches) {
        const auto b = value.toObject();
        // A relay coil may be a load (pickup current) or a source (follows its active state).
        const QString coil = kinds.value(b.value("coil").toString());
        if (b.contains("coil") && coil != "load" && !(b.value("kind") == "relay" && coil == "source"))
            return fail(QStringLiteral("Relay or source coil must reference a load branch."));
        if (b.contains("track") && !kinds.contains(b.value("track").toObject().value("branch").toString()))
            return fail(QStringLiteral("Tracked branch is unknown."));
    }
    const auto consumers = json.value("consumers").toObject();
    if (consumers.isEmpty()) return fail(QStringLiteral("Circuit needs consumers."));
    for (auto it = consumers.begin(); it != consumers.end(); ++it) {
        const auto c = it.value().toObject();
        // The alternator binding is the only one that observes a source: its output current.
        const QString loadKind = it.key() == QLatin1String("alternator") ? QStringLiteral("source") : QStringLiteral("load");
        if (!QSet<QString>{"ECM", "TCM", "starter", "fuel_pump", "alternator", "low_beam_left",
                "low_beam_right", "high_beam_left", "high_beam_right", "parking"}.contains(it.key())
            || !keys(c, {"positive", "negative", "minimumV", "load", "minimumA"}) || c.size() != 5
            || !nodes.contains(c.value("positive").toString())
            || !nodes.contains(c.value("negative").toString()) || c.value("positive") == c.value("negative")
            || !number(c.value("minimumV"), 1, 16) || !number(c.value("minimumA"), .001, 500)
            || kinds.value(c.value("load").toString()) != loadKind) return fail(QStringLiteral("Invalid electrical consumer."));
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
    const auto dtcs = definition.value("dtcs").toObject();
    for (auto it = dtcs.begin(); it != dtcs.end(); ++it) {
        const auto d = it.value().toObject();
        m_dtcs.insert(it.key(), {dtcFromString(d.value("code").toString()), d.value("title").toString()});
    }
    const auto nodes = definition.value("nodes").toObject();
    for (auto it = nodes.begin(); it != nodes.end(); ++it) { m_nodeIndex.insert(it.key(), static_cast<int>(m_nodes.size())); m_nodes.append(it.key()); }
    m_volts.resize(m_nodes.size());
    const auto branches = definition.value("branches").toArray();
    for (const auto &value : branches) {
        const auto b = value.toObject();
        Branch branch;
        branch.id = b.value("id").toString(); branch.name = b.value("name").toString(); branch.kind = b.value("kind").toString();
        branch.from = m_nodeIndex.value(b.value("from").toString()); branch.to = m_nodeIndex.value(b.value("to").toString());
        branch.ohms = b.value("ohms").toDouble(); branch.ratingA = b.value("ratingA").toDouble();
        branch.control = b.value("control").toString(); branch.pullInA = b.value("pullInA").toDouble(.07);
        branch.volts = branch.emf = b.value("volts").toDouble();
        branch.normallyClosed = b.value("normallyClosed").toBool();
        branch.maxA = b.value("maxA").toDouble(0);
        branch.rectifier = b.value("rectifier").toBool();
        branch.lowVolts = b.value("lowVolts").toDouble();
        const auto sense = b.value("lowSense").toObject();
        if (!sense.isEmpty()) {
            branch.senseP = m_nodeIndex.value(sense.value("positive").toString());
            branch.senseN = m_nodeIndex.value(sense.value("negative").toString());
            branch.belowV = sense.value("belowV").toDouble();
        }
        const auto track = b.value("track").toObject();
        branch.fullScaleA = track.value("fullScaleA").toDouble(1);
        branch.atZeroV = track.value("atZeroV").toDouble(); branch.atFullV = track.value("atFullV").toDouble();
        branch.closed = branch.kind != "relay" && branch.kind != "source";
        m_branchIndex.insert(branch.id, static_cast<int>(m_branches.size())); m_branches.append(branch);
    }
    for (int i = 0; i < m_branches.size(); ++i) {
        const auto b = branches.at(i).toObject();
        if (b.contains("coil")) m_branches[i].coil = m_branchIndex.value(b.value("coil").toString());
        if (b.contains("track")) m_branches[i].track = m_branchIndex.value(b.value("track").toObject().value("branch").toString());
    }
    m_primeMs = definition.value("primeMs").toInt(2000);
    const auto battery = definition.value("battery").toObject();
    m_batteryOhms = battery.value("ohms").toDouble(0);
    m_capacityAh = battery.value("capacityAh").toDouble(0);
    m_initialSoc = battery.value("initialSoc").toDouble(1);
}

double ElectricalCircuit::resistance(const Branch &b) const
{
    if (!b.closed || b.blown || b.loadOpen || b.fault.type == FaultType::OpenCircuit) return 0;
    return b.ohms + (b.fault.type == FaultType::Resistance ? (b.fault.hasP1 ? b.fault.p1 : 1.0) : 0.0);
}

void ElectricalCircuit::updateEmfs()
{
    // Regulator set-point inputs and sensor outputs react to the previous solution. Like the
    // battery EMF they drift continuously and are picked up at the 10 ms solve cadence; switch,
    // control and fault changes still re-solve immediately.
    for (auto &b : m_branches) {
        if (b.kind != "source") continue;
        double emf = b.volts;
        if (b.track >= 0) {
            // A tracked source counts delivered current; other branches count magnitude.
            const auto &tracked = m_branches[b.track];
            const double amps = tracked.kind == "source" ? std::max(0.0, tracked.currentA) : std::abs(tracked.currentA);
            const double x = std::clamp(amps / b.fullScaleA, 0.0, 1.0);
            emf = b.atZeroV + (b.atFullV - b.atZeroV) * x;
        }
        if (b.senseP >= 0 && m_volts[b.senseP] && m_volts[b.senseN] && *m_volts[b.senseP] - *m_volts[b.senseN] < b.belowV)
            emf = b.lowVolts;
        b.emf = emf;
    }
}

void ElectricalCircuit::solve(double batteryV)
{
    // Work per connected island. Ground is always a fixed reference; the battery is fixed too
    // unless its internal resistance is modelled. An island without a reference stays floating,
    // with no artificial grounding resistor.
    const int count = static_cast<int>(m_nodes.size()), battery = m_nodeIndex.value("battery"), ground = m_nodeIndex.value("ground");
    const bool idealBattery = m_batteryOhms <= 0;
    const int shortReturn = m_nodeIndex.value(m_definition.value("shortReturn").toString(), ground);
    std::vector<std::vector<double>> g(static_cast<size_t>(count), std::vector<double>(static_cast<size_t>(count), 0));
    std::vector<double> injected(static_cast<size_t>(count), 0);
    const auto link = [&](int a, int b, double conductance) {
        g[a][a] += conductance; g[b][b] += conductance; g[a][b] -= conductance; g[b][a] -= conductance;
    };
    for (const auto &b : m_branches) {
        const double r = resistance(b);
        const bool limited = b.kind == "source" && b.limited;
        if (r > 0 && !limited) link(b.from, b.to, 1.0 / r);
        // A conducting source is a Norton equivalent, EMF/R pushed out of its positive ("from")
        // terminal; at its current limit it is a constant-current source without conductance.
        if (r > 0 && b.kind == "source") {
            const double out = limited ? b.maxA : b.emf / r;
            injected[b.from] += out; injected[b.to] -= out;
        }
        if (b.fault.type == FaultType::ShortToGround) link(b.to, shortReturn, 100.0); // estimated 10 mOhm fault
    }
    if (m_batteryConducting) { link(battery, ground, 1.0 / m_batteryOhms); injected[battery] += batteryV / m_batteryOhms; }
    m_volts.fill(std::nullopt); m_volts[ground] = 0;
    if (idealBattery) m_volts[battery] = batteryV;
    const auto fixed = [&](int node) { return node == ground || (idealBattery && node == battery); };
    QSet<int> seen;
    for (int root = 0; root < count; ++root) {
        if (seen.contains(root)) continue;
        QList<int> island{root}; seen.insert(root);
        for (int p = 0; p < island.size(); ++p)
            for (int next = 0; next < count; ++next)
                if (next != island[p] && g[island[p]][next] != 0 && !seen.contains(next)) { seen.insert(next); island.append(next); }
        // A source alone does not define an island's absolute voltage.
        if (std::none_of(island.begin(), island.end(), fixed)) continue;
        QList<int> unknown;
        for (int node : island) if (!fixed(node)) unknown.append(node);
        const int n = static_cast<int>(unknown.size());
        std::vector<std::vector<double>> a(static_cast<size_t>(n), std::vector<double>(static_cast<size_t>(n + 1), 0));
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) a[i][j] = g[unknown[i]][unknown[j]];
            a[i][n] = injected[unknown[i]] - (idealBattery ? g[unknown[i]][battery] * batteryV : 0.0);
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
        // Loads report current consumed; a source reports current delivered from its positive terminal.
        if (r <= 0 || !m_volts[b.from] || !m_volts[b.to]) { b.currentA = 0; continue; }
        const double across = *m_volts[b.from] - *m_volts[b.to];
        b.currentA = b.kind != "source" ? across / r : b.limited ? b.maxA : (b.emf - across) / r;
    }
}

void ElectricalCircuit::step(qint64 nowMs, double batteryV, const QHash<QString, bool> &controls, bool batteryDepleted)
{
    if (!fitted()) return;
    batteryDepleted = internalBattery() && batteryDepleted;
    if (!m_dirty && controls == m_controls && batteryDepleted == m_batteryDepleted && nowMs - m_lastMs < 10) return;
    m_snapshotValid = false;
    updateEmfs();
    m_controls = controls; m_lastMs = nowMs; m_dirty = false; m_batteryEmf = batteryV;
    m_batteryDepleted = batteryDepleted;
    m_batteryConducting = internalBattery() && !batteryDepleted;
    for (auto &b : m_branches) if (b.kind == "switch") b.closed = b.control == "always" || controls.value(b.control);
    const auto commanded = [&](const Branch &b) { return b.control == "always" || controls.value(b.control); };
    QList<Branch *> relays, sources;
    for (auto &b : m_branches) {
        if (b.kind == "relay") relays.append(&b);
        if (b.kind == "source") sources.append(&b);
    }
    const auto contactState = [&] {
        QByteArray state;
        for (const auto *relay : relays) state.append(static_cast<char>(relay->closed));
        for (const auto *source : sources) {
            state.append(static_cast<char>(source->closed));
            state.append(static_cast<char>(source->active));
            state.append(static_cast<char>(source->limited));
        }
        state.append(static_cast<char>(m_batteryConducting));
        return state;
    };
    QSet<Branch *> heldOpen;
    QList<QByteArray> history{contactState()};
    // If contact states repeat, hold one chattering relay open for this solve. A fuse trip
    // changes the topology, so retry all relays. Bound the work for non-settling networks.
    bool settled = false;
    const auto maxPasses = std::max<qsizetype>(32, 2 * m_branches.size());
    for (qsizetype pass = 0; pass < maxPasses; ++pass) {
        solve(batteryV);
        bool changed = false;
        if (batteryDepleted) {
            // Reconnect the empty battery only while another source drives its terminal above its EMF.
            const auto terminal = batteryTerminalV();
            const double tolerance = m_batteryConducting ? -1e-9 : 1e-9;
            const bool charging = terminal && *terminal > batteryV + tolerance;
            if (charging != m_batteryConducting) {
                m_batteryConducting = charging;
                changed = true;
            }
        }
        for (auto &b : m_branches) if (b.kind == "relay" || b.kind == "source") {
            bool energised = true;
            if (b.coil >= 0) {
                const auto &coil = m_branches[b.coil];
                energised = coil.kind == "source" ? coil.active : std::abs(coil.currentA) >= b.pullInA;
            }
            if (b.kind == "relay") {
                const bool closed = !heldOpen.contains(&b) && (energised != b.normallyClosed);
                if (closed != b.closed) { b.closed = closed; changed = true; }
                continue;
            }
            // Source: active when energised and commanded. A rectified output (an alternator B
            // terminal) then conducts only forward; a driven output (a sensor or PCM stage) also
            // sinks current. An optional limit caps the delivered current.
            const bool active = energised && commanded(b);
            bool conducting = b.closed, limited = b.limited;
            const auto across = m_volts[b.from] && m_volts[b.to]
                ? std::optional<double>(*m_volts[b.from] - *m_volts[b.to]) : std::nullopt;
            const double internal = b.ohms + (b.fault.type == FaultType::Resistance ? (b.fault.hasP1 ? b.fault.p1 : 1.0) : 0.0);
            if (!active) {
                conducting = limited = false;
            } else if (!conducting) {
                // A rectifier is forward-biased once the EMF exceeds the terminal voltage.
                conducting = !b.rectifier || !across || b.emf > *across;
                limited = false;
            } else if (limited) {
                // Without a voltage reference in current-limit mode, retry as a voltage source.
                limited = across && (b.emf - *across) / internal >= b.maxA;
            } else if (b.rectifier && b.currentA < -1e-6) { // tolerance: an idle output is ~0 A
                conducting = false; // the rectifier blocks reverse current
            } else if (b.maxA > 0 && b.currentA > b.maxA) {
                limited = true;
            }
            if (active != b.active || conducting != b.closed || limited != b.limited) {
                b.active = active; b.closed = conducting; b.limited = limited; changed = true;
            }
        }
        if (changed) {
            const QByteArray next = contactState();
            const auto cycleStart = history.indexOf(next);
            if (cycleStart < 0) {
                history.append(next);
                continue;
            }
            const auto cycleBegin = history.cbegin() + cycleStart + 1;
            qsizetype relay = 0;
            while (relay < relays.size() && std::none_of(cycleBegin, history.cend(),
                       [&](const QByteArray &state) { return state[relay] != next[relay]; }))
                ++relay;
            if (relay == relays.size()) break;
            heldOpen.insert(relays[relay]);
            relays[relay]->closed = false;
            history = {contactState()};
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
        if (trip < 0) {
            settled = true;
            break;
        }
        m_branches[trip].blown = true;
        heldOpen.clear();
        history = {contactState()};
    }
    if (!settled) { m_volts.fill(std::nullopt); for (auto &b : m_branches) b.currentA = 0; }
}

QList<FaultType> ElectricalCircuit::faultTypes(const QString &id) const
{
    if (!contains(id)) return {};
    const auto &b = m_branches.at(m_branchIndex.value(id));
    QList<FaultType> types{FaultType::OpenCircuit, FaultType::Resistance};
    if (b.kind != "load" && b.kind != "source" && m_nodes[b.to] != "ground" && m_nodes[b.to] != "battery") types.append(FaultType::ShortToGround);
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
void ElectricalCircuit::repairAll()
{
    for (auto &b : m_branches) { b.fault = {}; b.blown = false; b.loadOpen = false; }
    m_dirty = true;
    m_snapshotValid = false;
}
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
std::optional<double> ElectricalCircuit::signal(const QString &name) const
{
    const auto s = m_definition.value("signals").toObject().value(name).toObject();
    if (s.isEmpty()) return {};
    return voltage(s.value("positive").toString(), s.value("negative").toString());
}
std::optional<double> ElectricalCircuit::batteryCurrentA() const
{
    if (!internalBattery()) return {};
    if (!m_batteryConducting) return 0.0;
    const auto terminal = batteryTerminalV();
    if (!terminal) return {};
    const double current = (m_batteryEmf - *terminal) / m_batteryOhms;
    return m_batteryDepleted ? std::min(0.0, current) : current;
}
double ElectricalCircuit::branchCurrent(const QString &id) const
{
    return contains(id) ? m_branches.at(m_branchIndex.value(id)).currentA : 0.0;
}
int ElectricalCircuit::consumerBranch(const QString &consumer) const
{
    const auto binding = m_definition.value("consumers").toObject().value(consumer).toObject();
    return m_branchIndex.value(binding.value("load").toString(), -1);
}
void ElectricalCircuit::setLoadOpen(const QString &consumer, bool open)
{
    const int index = consumerBranch(consumer);
    if (index < 0 || m_branches[index].loadOpen == open) return;
    m_branches[index].loadOpen = open;
    m_dirty = true;
    m_snapshotValid = false;
}
bool ElectricalCircuit::loadOpen(const QString &consumer) const
{
    const int index = consumerBranch(consumer);
    return index >= 0 && (m_branches.at(index).loadOpen || m_branches.at(index).fault.type == FaultType::OpenCircuit);
}
bool ElectricalCircuit::supplied(const QString &consumer) const
{
    const auto c = m_definition.value("consumers").toObject().value(consumer).toObject();
    if (c.isEmpty()) return true; // no binding: preserve the original simulation
    const auto v = voltage(c.value("positive").toString(), c.value("negative").toString());
    const auto &load = m_branches.at(m_branchIndex.value(c.value("load").toString()));
    // A source binding counts only delivered (forward) current.
    const double current = load.kind == "source" ? load.currentA : std::abs(load.currentA);
    return v && *v >= c.value("minimumV").toDouble() && current >= c.value("minimumA").toDouble();
}
QVariantMap ElectricalCircuit::branchState(int i) const
{
    const auto &b = m_branches[i];
    const auto drop = voltage(m_nodes[b.from], m_nodes[b.to]);
    return QVariantMap{{"id", b.id}, {"name", b.name}, {"kind", b.kind}, {"from", m_nodes[b.from]}, {"to", m_nodes[b.to]},
        {"currentA", b.currentA}, {"dropV", drop ? QVariant(*drop) : QVariant()}, {"known", drop.has_value()},
        {"closed", resistance(b) > 0}, {"blown", b.blown}, {"ratingA", b.ratingA}, {"volts", b.kind == "source" ? b.emf : 0.0},
        {"active", b.kind == "source" ? b.active : resistance(b) > 0}, {"limited", b.limited},
        {"faulted", b.blown || b.loadOpen || b.fault.type != FaultType::None},
        {"evidence", m_definition.value("branches").toArray().at(i).toObject().value("evidence").toObject().toVariantMap()}};
}

QVariantMap ElectricalCircuit::batterySnapshot() const
{
    if (!internalBattery())
        return {};
    const auto terminal = batteryTerminalV();
    const auto current = batteryCurrentA();
    return QVariantMap{{"emfV", m_batteryEmf}, {"ohms", m_batteryOhms},
        {"terminalV", terminal ? QVariant(*terminal) : QVariant()},
        {"currentA", current ? QVariant(*current) : QVariant()}};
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
    QVariantMap result{{"fitted", fitted()}, {"nodes", nodes}, {"branches", branches}};
    if (internalBattery())
        result.insert("battery", batterySnapshot());
    m_snapshot = result;
    m_snapshotValid = true;
    return result;
}
std::optional<ProfileDtc> ElectricalCircuit::dtc(const QString &monitor) const
{
    const auto it = m_dtcs.constFind(monitor);
    return it == m_dtcs.cend() ? std::nullopt : std::optional(*it);
}

QString ElectricalCircuit::dtcTitle(quint32 code) const
{
    for (const auto &d : m_dtcs)
        if ((d.code >> 8) == (code >> 8)) return d.title;
    return {};
}

} // namespace ecusim
