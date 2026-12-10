#include "sim/ScenarioRunner.h"

#include "sim/Simulation.h"
#include "ecu/Ecus.h"

#include <QFile>
#include <QtConcurrent/QtConcurrent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStringList>

#include <cmath>

namespace ecusim {

namespace {
/// Tokens a lesson can use in UDS requests and expected responses for values of the vehicle it
/// runs on: {absFactoryCoding} is the ABS variant coding of the fitted tyres and equipment
/// (flags, rolling circumference in mm), e.g. "00 07 9C" for the generic sedan.
QString expandTokens(QString text, Simulation &sim)
{
    static const QString absCoding = QStringLiteral("{absFactoryCoding}");
    if (text.contains(absCoding)) {
        const int mm = sim.abs().factoryCircumferenceMm();
        text.replace(absCoding, QStringLiteral("%1 %2 %3").arg(sim.abs().defaultFlags(), 2, 16, QLatin1Char('0'))
                                    .arg(mm >> 8, 2, 16, QLatin1Char('0')).arg(mm & 0xFF, 2, 16, QLatin1Char('0')));
    }
    return text;
}
} // namespace

ScenarioRunner::ScenarioRunner(Simulation &sim)
    : m_sim(sim)
{
}

bool ScenarioRunner::loadFile(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("Cannot open %1: %2").arg(path, file.errorString());
        return false;
    }
    return loadJson(file.readAll(), error);
}

QStringList ScenarioRunner::lessonSimulations(const QJsonObject &lesson)
{
    // Lessons written before vehicle kinds existed are for the automatic car.
    const QJsonValue value = lesson.value(QLatin1String("simulations"));
    if (!value.isArray())
        return {VehicleConfig::kindId(VehicleKind::AutomaticCar)};
    QStringList kinds;
    for (const QJsonValue &v : value.toArray())
        kinds.append(v.toString());
    return kinds;
}

bool ScenarioRunner::passesOn(const VehicleConfig &config, const QByteArray &json, const std::atomic_bool *cancel)
{
    const auto cancelled = [cancel] { return cancel && cancel->load(std::memory_order_relaxed); };
    if (cancelled())
        return false;
    const QJsonObject lesson = QJsonDocument::fromJson(json).object();
    Simulation sim(config.united(VehicleConfig::fromJson(lesson.value(QLatin1String("equipment")).toArray())));
    if (!sim.scenario().loadJson(json))
        return false;
    sim.scenario().start();
    sim.runUntil([&] { return sim.scenario().finished() || cancelled(); }, kMaxLessonMs);
    return !cancelled() && sim.scenario().state() == State::Passed;
}

QFuture<QStringList> ScenarioRunner::passingLessons(const VehicleConfig &config,
    QList<std::pair<QString, QByteArray>> lessons, std::shared_ptr<const std::atomic_bool> cancel)
{
    // Each lesson builds its own Simulation from copies: nothing is shared with the caller's or
    // between lessons, so they run in parallel. One task per lesson, below the default priority,
    // hands a thread back after each lesson: an add-on scan queued meanwhile is not held up.
    QStringList paths;
    QList<QFuture<bool>> runs;
    for (auto &[path, json] : lessons) {
        paths.append(path);
        runs.append(QtConcurrent::task([config, json = std::move(json), cancel] {
            return passesOn(config, json, cancel.get());
        }).withPriority(-1).spawn());
    }
    return QtFuture::whenAll(runs.begin(), runs.end()).then([paths](const QList<QFuture<bool>> &done) {
        QStringList passed;
        for (qsizetype i = 0; i < done.size(); ++i)
            if (done.at(i).result())
                passed.append(paths.at(i));
        return passed;
    });
}

bool ScenarioRunner::loadJson(const QByteArray &json, QString *error)
{
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (!doc.isObject() || !doc.object().value(QLatin1String("steps")).isArray()) {
        if (error)
            *error = parseError.error != QJsonParseError::NoError
                ? parseError.errorString()
                : QStringLiteral("scenario must be an object with a \"steps\" array");
        return false;
    }
    stop();
    const QJsonObject root = doc.object();
    if (!lessonSimulations(root).contains(m_sim.config().kindId())) {
        if (error)
            *error = QStringLiteral("This lesson is written for another kind of vehicle");
        return false;
    }
    m_name = root.value(QLatin1String("name")).toString(QStringLiteral("Unnamed scenario"));
    m_description = root.value(QLatin1String("description")).toString();
    m_steps = root.value(QLatin1String("steps")).toArray();
    m_log.clear();
    m_state = State::Idle;
    return true;
}

void ScenarioRunner::start()
{
    ++m_generation;
    m_log.clear();
    m_index = 0;
    m_failures = 0;
    m_wait = Wait::None;
    m_state = State::Running;
    add(ScenarioLogEntry::Level::Info, QStringLiteral("Scenario started: %1").arg(m_name));
}

void ScenarioRunner::stop()
{
    ++m_generation;
    if (m_state == State::Running) {
        m_state = State::Idle;
        add(ScenarioLogEntry::Level::Info, QStringLiteral("Scenario stopped"));
    }
    m_wait = Wait::None;
}

void ScenarioRunner::add(ScenarioLogEntry::Level level, const QString &text)
{
    const ScenarioLogEntry entry{m_now, level, text};
    m_log.append(entry);
    if (onLog)
        onLog(entry);
}

void ScenarioRunner::fail(const QString &text)
{
    ++m_failures;
    add(ScenarioLogEntry::Level::Fail, text);
}

bool ScenarioRunner::signalFresh(const QString &name, int maxAgeMs) const
{
    const qint64 age = m_sim.signalAgeMs(name);
    return age >= 0 && age <= maxAgeMs;
}

bool ScenarioRunner::compare(double actual, const QString &op, double expected)
{
    if (op == QLatin1String("==") || op.isEmpty())
        return std::abs(actual - expected) < 1e-6;
    if (op == QLatin1String("!="))
        return std::abs(actual - expected) >= 1e-6;
    if (op == QLatin1String(">"))
        return actual > expected;
    if (op == QLatin1String(">="))
        return actual >= expected;
    if (op == QLatin1String("<"))
        return actual < expected;
    if (op == QLatin1String("<="))
        return actual <= expected;
    return false;
}

void ScenarioRunner::tick(qint64 nowMs)
{
    m_now = nowMs;
    if (m_state != State::Running)
        return;

    while (m_index < m_steps.size()) {
        switch (m_wait) {
        case Wait::Time:
            if (nowMs < m_waitUntil)
                return;
            break;
        case Wait::Signal: {
            const double actual = m_sim.signal(m_waitSignal);
            if (signalFresh(m_waitSignal, m_waitMaxAgeMs) && compare(actual, m_waitOp, m_waitValue))
                pass(QStringLiteral("%1 %2 %3 reached (%4)").arg(m_waitSignal, m_waitOp).arg(m_waitValue).arg(actual));
            else if (nowMs >= m_waitUntil)
                fail(QStringLiteral("Timeout waiting for %1 %2 %3 (is %4)")
                         .arg(m_waitSignal, m_waitOp)
                         .arg(m_waitValue)
                         .arg(actual));
            else
                return;
            break;
        }
        case Wait::Diag:
            return; // the tester callback moves on
        case Wait::None:
            execute(m_steps.at(m_index).toObject());
            if (m_wait != Wait::None)
                continue; // evaluate the new wait condition right away
            break;
        }
        m_wait = Wait::None;
        ++m_index;
    }

    m_state = m_failures == 0 ? State::Passed : State::Failed;
    add(m_failures == 0 ? ScenarioLogEntry::Level::Pass : ScenarioLogEntry::Level::Fail,
        m_failures == 0 ? QStringLiteral("Scenario passed")
                        : QStringLiteral("Scenario failed: %1 expectation(s) not met").arg(m_failures));
}

void ScenarioRunner::execute(const QJsonObject &step)
{
    const QString action = step.value(QLatin1String("action")).toString();
    const QJsonValue value = step.value(QLatin1String("value"));
    DriverInputs &driver = m_sim.driver();
    const auto act = [this](const QString &text) { add(ScenarioLogEntry::Level::Action, text); };

    if (const QString note = step.value(QLatin1String("note")).toString(); !note.isEmpty())
        add(ScenarioLogEntry::Level::Info, note);

    if (action == QLatin1String("log")) {
        add(ScenarioLogEntry::Level::Info, step.value(QLatin1String("text")).toString());
    } else if (action == QLatin1String("ignition")) {
        const bool on = value.toString() == QLatin1String("on") || value.toBool();
        driver.ignition = on ? Ignition::On : Ignition::Off;
        act(QStringLiteral("Ignition %1").arg(on ? QLatin1String("on") : QLatin1String("off")));
    } else if (action == QLatin1String("startEngine")) {
        m_sim.requestEngineStart();
        act(QStringLiteral("Start engine"));
    } else if (action == QLatin1String("warmUp")) {
        m_sim.vehicle().setCoolantTemp(88.0);
        m_sim.vehicle().setTransTemp(75.0);
        act(QStringLiteral("Engine and transmission at operating temperature"));
    } else if (action == QLatin1String("selector")) {
        const QString position = value.toString().toUpper();
        const int index = position.size() == 1 ? static_cast<int>(QStringLiteral("PRND").indexOf(position)) : -1;
        if (index < 0) {
            fail(QStringLiteral("Unknown selector position '%1'").arg(value.toString()));
        } else if (static_cast<Selector>(index) == Selector::R && m_sim.vehicle().params().reverseRatio <= 0.0) {
            fail(QStringLiteral("Reverse is unavailable on this vehicle."));
        } else {
            driver.selector = static_cast<Selector>(index);
            act(QStringLiteral("Selector %1").arg(position));
        }
    } else if (action == QLatin1String("manualGear")) {
        const int gear = value.toInt();
        const bool reverse = m_sim.vehicle().params().reverseRatio > 0.0;
        if (!m_sim.config().manual() || driver.clutch < DriverInputs::kClutchDisengaged || gear < (reverse ? -1 : 0) || gear > m_sim.vehicle().params().gearCount
            || !shiftReachable(m_sim.vehicle().params(), driver.manualGear, gear)
            || ((gear < 0 || driver.manualGear < 0) && m_sim.vehicle().speedKph() > 1)) {
            fail(QStringLiteral("Manual shift requires a valid gear one lever stroke away on a sequential gearbox, "
                                "clutch pulled, and standstill for reverse"));
        } else {
            driver.manualGear = gear;
            driver.selector = gear < 0 ? Selector::R : gear > 0 ? Selector::D : Selector::N;
            act(QStringLiteral("Manual gear %1").arg(gear));
        }
    } else if (action == QLatin1String("clutch")) {
        driver.clutch = std::clamp(value.toDouble() / 100.0, 0.0, 1.0);
        act(QStringLiteral("Clutch pulled %1 %").arg(value.toDouble()));
    } else if (action == QLatin1String("rearBrake")) {
        driver.rearBrake = std::clamp(value.toDouble() / 100.0, 0.0, 1.0);
        act(QStringLiteral("Rear brake %1 %").arg(value.toDouble()));
    } else if (action == QLatin1String("throttle")) {
        driver.throttlePedal = value.toDouble() / 100.0;
        act(QStringLiteral("Accelerator pedal %1 %").arg(value.toDouble()));
    } else if (action == QLatin1String("brake")) {
        driver.brakePedal = value.toDouble() / 100.0;
        act(QStringLiteral("Brake pedal %1 %").arg(value.toDouble()));
    } else if (action == QLatin1String("parkBrake")) {
        driver.parkBrake = value.toBool() || value.toString() == QLatin1String("on");
        act(QStringLiteral("Park brake %1").arg(driver.parkBrake ? QLatin1String("applied") : QLatin1String("released")));
    } else if (action == QLatin1String("steering")) {
        driver.steering = std::clamp(value.toDouble(), -540.0, 540.0);
        act(QStringLiteral("Steering wheel at %1 deg").arg(driver.steering));
    } else if (action == QLatin1String("surface")) {
        const qsizetype index = QStringList{QStringLiteral("dry"), QStringLiteral("wet"), QStringLiteral("snow"),
            QStringLiteral("ice")}.indexOf(value.toString().toLower());
        if (index < 0) {
            fail(QStringLiteral("Unknown road surface '%1'").arg(value.toString()));
        } else {
            driver.surface = static_cast<int>(index);
            act(QStringLiteral("Road: %1").arg(value.toString()));
        }
    } else if (action == QLatin1String("crash")) {
        act(QStringLiteral("Frontal crash at %1 km/h").arg(m_sim.vehicle().speedKph(), 0, 'f', 0));
        m_sim.crash();
    } else if (action == QLatin1String("replaceAirbags")) {
        m_sim.replaceAirbags();
        act(QStringLiteral("New airbags fitted"));
    } else if (action == QLatin1String("tyre")) {
        // { "action": "tyre", "wheel": "FL", "value": 1.6 } - cold pressure in bar
        const QString w = step.value(QLatin1String("wheel")).toString().toUpper();
        const qsizetype wheel = QStringList{QStringLiteral("FL"), QStringLiteral("FR"), QStringLiteral("RL"),
            QStringLiteral("RR")}.indexOf(w);
        if (wheel < 0) {
            fail(QStringLiteral("Unknown wheel '%1'").arg(w));
        } else {
            m_sim.vehicle().setTyrePressureCold(static_cast<int>(wheel), value.toDouble());
            act(QStringLiteral("Tyre %1 at %2 bar (cold)").arg(w).arg(value.toDouble()));
        }
    } else if (action == QLatin1String("fuel")) {
        m_sim.vehicle().setFuelLevel(value.toDouble());
        act(QStringLiteral("Fuel in the tank: %1 l").arg(m_sim.vehicle().fuelLevel()));
    } else if (action == QLatin1String("headlamps")) {
        const QString v = value.toString();
        driver.headlamps = v == QLatin1String("low") ? 2 : v == QLatin1String("park") ? 1 : 0;
        act(QStringLiteral("Headlamps %1").arg(v));
    } else if (action == QLatin1String("input")) {
        const QString name = step.value(QLatin1String("name")).toString();
        const bool on = value.toBool();
        if (name == QLatin1String("highBeam"))
            driver.highBeam = on;
        else if (name == QLatin1String("turnLeft")) {
            driver.turnLeft = on; // one stalk: left and right exclude each other, as in the UI
            driver.turnRight = driver.turnRight && !on;
        } else if (name == QLatin1String("turnRight")) {
            driver.turnRight = on;
            driver.turnLeft = driver.turnLeft && !on;
        }
        else if (name == QLatin1String("hazard"))
            driver.hazard = on;
        else if (name == QLatin1String("sideStand")) driver.sideStand = on;
        else if (name == QLatin1String("engineStop")) driver.engineStop = on;
        else if (name == QLatin1String("tippedOver")) driver.tippedOver = on;
        else if (name == QLatin1String("seatBelt"))
            driver.seatBelt = on;
        else if (name == QLatin1String("doorLock"))
            driver.doorLock = on;
        else if (const qsizetype door = QStringList{QStringLiteral("doorFL"), QStringLiteral("doorFR"),
                     QStringLiteral("doorRL"), QStringLiteral("doorRR")}
                         .indexOf(name);
                 door >= 0)
            driver.doorAjar[static_cast<size_t>(door)] = on;
        else {
            fail(QStringLiteral("Unknown input '%1'").arg(name));
            return;
        }
        act(QStringLiteral("%1 %2").arg(name, on ? QLatin1String("on") : QLatin1String("off")));
    } else if (action == QLatin1String("wait")) {
        m_wait = Wait::Time;
        m_waitUntil = m_now + step.value(QLatin1String("ms")).toInt();
    } else if (action == QLatin1String("waitFor")) {
        m_wait = Wait::Signal;
        m_waitSignal = step.value(QLatin1String("signal")).toString();
        m_waitOp = step.value(QLatin1String("op")).toString(QStringLiteral("=="));
        m_waitValue = value.toDouble();
        m_waitMaxAgeMs = step.value(QLatin1String("maxAgeMs")).toInt(kDefaultMaxSignalAgeMs);
        m_waitUntil = m_now + step.value(QLatin1String("timeout")).toInt(10000);
    } else if (action == QLatin1String("inject")) {
        const QString target = step.value(QLatin1String("target")).toString();
        Fault fault;
        fault.type = faultTypeFromName(step.value(QLatin1String("fault")).toString());
        fault.hasP1 = step.contains(QLatin1String("p1"));
        fault.p1 = step.value(QLatin1String("p1")).toDouble();
        fault.p2 = step.value(QLatin1String("p2")).toDouble();
        if (m_sim.injectFault(target, fault))
            act(QStringLiteral("Fault injected: %1 - %2").arg(target, faultTypeLabel(fault.type)));
        else
            fail(QStringLiteral("Cannot inject '%1' into '%2'")
                     .arg(step.value(QLatin1String("fault")).toString(), target));
    } else if (action == QLatin1String("clearFault")) {
        const QString target = step.value(QLatin1String("target")).toString(QStringLiteral("all"));
        if (target == QLatin1String("all"))
            m_sim.clearAllFaults();
        else
            m_sim.clearFault(target);
        act(QStringLiteral("Fault removed: %1").arg(target));
    } else if (action == QLatin1String("expect")) {
        expect(step);
    } else if (action == QLatin1String("uds")) {
        sendUds(step);
    } else if (action == QLatin1String("unlock")) {
        unlock(step.value(QLatin1String("ecu")).toString());
    } else {
        fail(QStringLiteral("Unknown action '%1'").arg(action));
    }
}

void ScenarioRunner::expect(const QJsonObject &step)
{
    if (step.contains(QLatin1String("voltage"))) {
        const QString positive = step.value(QLatin1String("voltage")).toString();
        const QString negative = step.value(QLatin1String("reference")).toString(QStringLiteral("ground"));
        const auto actual = m_sim.electrical().voltage(positive, negative);
        const QString op = step.value(QLatin1String("op")).toString(QStringLiteral("=="));
        const double expected = step.value(QLatin1String("value")).toDouble();
        if (!step.value(QLatin1String("value")).isDouble() || !std::isfinite(expected)) {
            fail(QStringLiteral("Voltage expectation needs a finite numeric value"));
            return;
        }
        if (!actual) {
            fail(QStringLiteral("Voltage %1 to %2 has no known reference").arg(positive, negative));
            return;
        }
        const QString text = QStringLiteral("Voltage %1 to %2 %3 %4 V (is %5)")
            .arg(positive, negative, op).arg(expected).arg(*actual);
        if (compare(*actual, op, expected)) pass(text); else fail(text);
    } else if (step.contains(QLatin1String("ecuOnline"))) {
        const QString name = step.value(QLatin1String("ecuOnline")).toString();
        const auto ecu = m_sim.ecu(name);
        if (!ecu || !step.value(QLatin1String("value")).isBool()) {
            fail(QStringLiteral("Invalid ECU online expectation: %1").arg(name));
            return;
        }
        const bool expected = step.value(QLatin1String("value")).toBool();
        const QString text = QStringLiteral("%1 is %2").arg(name, ecu->awake() ? QStringLiteral("online") : QStringLiteral("offline"));
        if (ecu->awake() == expected) pass(text); else fail(text);
    } else if (step.contains(QLatin1String("signal"))) {
        const QString name = step.value(QLatin1String("signal")).toString();
        const QString op = step.value(QLatin1String("op")).toString(QStringLiteral("=="));
        const double expected = step.value(QLatin1String("value")).toDouble();
        const double actual = m_sim.signal(name);
        const int maxAge = step.value(QLatin1String("maxAgeMs")).toInt(kDefaultMaxSignalAgeMs);
        if (!signalFresh(name, maxAge)) {
            const qint64 age = m_sim.signalAgeMs(name);
            fail(age < 0 ? QStringLiteral("%1 was never received").arg(name)
                         : QStringLiteral("%1 is stale: last received %2 ms ago").arg(name).arg(age));
            return;
        }
        const QString text = QStringLiteral("%1 %2 %3 (is %4)").arg(name, op).arg(expected).arg(actual);
        if (compare(actual, op, expected))
            pass(text);
        else
            fail(text);
    } else if (step.contains(QLatin1String("dtc"))) {
        const QString ecuName = step.value(QLatin1String("ecu")).toString();
        const QString codeText = step.value(QLatin1String("dtc")).toString();
        const QString status = step.value(QLatin1String("status")).toString(QStringLiteral("confirmed"));
        const Ecu *ecu = m_sim.ecu(ecuName);
        const quint32 code = dtcFromString(codeText);
        if (!ecu || code == 0xFFFFFFFF) {
            fail(QStringLiteral("Bad DTC expectation: %1 in %2").arg(codeText, ecuName));
            return;
        }
        const bool exact = QString(codeText).remove(QLatin1Char('-')).size() == 7;
        quint8 combined = 0;
        bool matched = false;
        for (const DtcEntry &e : ecu->dtcs().entries()) {
            if (exact ? e.def.code == code : (e.def.code >> 8) == (code >> 8)) {
                combined |= e.status;
                matched = true;
            }
        }
        // Otherwise a typo or the wrong ECU would make "absent" / "notConfirmed" pass.
        if (!matched) {
            fail(QStringLiteral("%1 does not monitor %2").arg(ecuName, codeText));
            return;
        }
        bool ok = false;
        if (status == QLatin1String("confirmed"))
            ok = combined & DtcStatus::Confirmed;
        else if (status == QLatin1String("pending"))
            ok = combined & DtcStatus::Pending;
        else if (status == QLatin1String("testFailed"))
            ok = combined & DtcStatus::TestFailed;
        else if (status == QLatin1String("warning"))
            ok = combined & DtcStatus::WarningIndicatorRequested;
        else if (status == QLatin1String("stored"))
            ok = combined & (DtcStatus::Pending | DtcStatus::Confirmed);
        else if (status == QLatin1String("notConfirmed"))
            ok = !(combined & DtcStatus::Confirmed);
        else if (status == QLatin1String("absent"))
            ok = !(combined & (DtcStatus::Pending | DtcStatus::Confirmed));
        const QString text = QStringLiteral("%1 %2 is %3 (status 0x%4)")
                                 .arg(ecuName, codeText, status)
                                 .arg(combined, 2, 16, QLatin1Char('0'));
        if (ok)
            pass(text);
        else
            fail(text);
    } else if (step.contains(QLatin1String("lamp"))) {
        const QString lamp = step.value(QLatin1String("lamp")).toString();
        const bool expected = step.value(QLatin1String("value")).toBool(true);
        const ClusterState &c = m_sim.ipc().state();
        bool actual = false;
        if (lamp == QLatin1String("mil"))
            actual = c.mil || c.milFlash; // flashing counts as on
        else if (lamp == QLatin1String("milFlashing"))
            actual = c.milFlash;
        else if (lamp == QLatin1String("esc"))
            actual = c.esc || c.escFlash;
        else if (lamp == QLatin1String("escFlashing"))
            actual = c.escFlash;
        else if (lamp == QLatin1String("airbag"))
            actual = c.airbag;
        else if (lamp == QLatin1String("seatBelt"))
            actual = c.seatBelt || m_sim.signal(QStringLiteral("BeltChime")) > 0.5; // flashing counts as on
        else if (lamp == QLatin1String("tpms"))
            actual = c.tpms || c.tpmsFlash;
        else if (lamp == QLatin1String("tpmsFlashing"))
            actual = c.tpmsFlash;
        else if (lamp == QLatin1String("abs"))
            actual = c.abs;
        else if (lamp == QLatin1String("tcs"))
            actual = c.tcs;
        else if (lamp == QLatin1String("battery"))
            actual = c.battery;
        else if (lamp == QLatin1String("coolant"))
            actual = c.coolantWarn;
        else if (lamp == QLatin1String("trans"))
            actual = c.transFault;
        else if (lamp == QLatin1String("lampFault"))
            actual = c.lampFault;
        else if (lamp == QLatin1String("door"))
            actual = c.doorAjar;
        else if (lamp == QLatin1String("lowBeam"))
            actual = c.lowBeam;
        else if (lamp == QLatin1String("highBeam"))
            actual = c.highBeam;
        else if (lamp == QLatin1String("oil"))
            actual = c.oilWarn;
        else if (lamp == QLatin1String("lowFuel"))
            actual = c.lowFuel;
        else if (lamp == QLatin1String("parkBrake"))
            actual = c.parkBrake || c.parkBrakeWarn; // flashing counts as on
        else {
            fail(QStringLiteral("Unknown lamp '%1'").arg(lamp));
            return;
        }
        const QString text = QStringLiteral("Cluster lamp '%1' is %2")
                                 .arg(lamp, actual ? QLatin1String("on") : QLatin1String("off"));
        if (actual == expected)
            pass(text);
        else
            fail(text + QStringLiteral(" - expected ") + (expected ? QLatin1String("on") : QLatin1String("off")));
    } else {
        fail(QStringLiteral("expect needs \"signal\", \"dtc\", \"lamp\", \"voltage\" or \"ecuOnline\""));
    }
}

void ScenarioRunner::diagDone()
{
    m_wait = Wait::None;
    ++m_index;
}

void ScenarioRunner::sendUds(const QJsonObject &step)
{
    const QString ecuName = step.value(QLatin1String("ecu")).toString();
    const quint32 id = DiagnosticTester::requestIdForEcu(ecuName);
    const QByteArray request = fromHex(expandTokens(step.value(QLatin1String("request")).toString(), m_sim));
    if (id == 0 || request.isEmpty()) {
        fail(QStringLiteral("Bad uds step: ecu '%1', request '%2'")
                 .arg(ecuName, step.value(QLatin1String("request")).toString()));
        return;
    }
    add(ScenarioLogEntry::Level::Action, QStringLiteral("%1 <- %2").arg(ecuName, toHex(request)));
    m_wait = Wait::Diag;
    m_sim.tester().request(id, request, [this, step, generation = m_generation](const DiagResult &result) {
        if (generation != m_generation)
            return; // the scenario was stopped or restarted meanwhile
        checkUds(step, result);
        diagDone();
    });
}

void ScenarioRunner::checkUds(const QJsonObject &step, const DiagResult &result)
{
    if (result.responses.isEmpty()) {
        if (step.value(QLatin1String("expectNoResponse")).toBool())
            pass(QStringLiteral("No response, as expected"));
        else
            fail(QStringLiteral("No response (timeout)"));
        return;
    }
    QStringList all;
    for (const DiagResponse &r : result.responses)
        all << QStringLiteral("%1 -> %2").arg(r.ecu, toHex(r.data));
    const QString received = all.join(QStringLiteral(" | "));

    // A typo in an expectation must not turn into "matches anything".
    const auto parse = [this](const char *key, const QString &text, QString *target) {
        const QByteArray bytes = fromHex(expandTokens(text, m_sim));
        if (bytes.isEmpty()) {
            fail(QStringLiteral("Invalid hex in \"%1\": '%2'").arg(QLatin1String(key), text));
            return false;
        }
        *target = toHex(bytes);
        return true;
    };
    // "expect" is one response prefix, or a list of alternatives (e.g. a value that depends on
    // the fitted equipment); any one of them may match.
    QStringList prefixes;
    const QJsonValue expectValue = step.value(QLatin1String("expect"));
    const QJsonArray expectList = expectValue.isArray() ? expectValue.toArray() : QJsonArray{expectValue};
    for (const QJsonValue &item : expectList) {
        const QString text = item.toString();
        if (text.trimmed().isEmpty())
            continue;
        QString prefix;
        if (!parse("expect", text, &prefix))
            return;
        prefixes << prefix;
    }
    QString contains, notContains;
    const std::pair<const char *, QString *> fields[] = {{"expectContains", &contains}, {"expectNotContains", &notContains}};
    for (const auto &[key, target] : fields) {
        const QString text = step.value(QLatin1String(key)).toString();
        if (!text.trimmed().isEmpty() && !parse(key, text, target))
            return;
    }
    bool ok = true;
    bool anyPrefix = prefixes.isEmpty();
    bool anyContains = contains.isEmpty();
    for (const DiagResponse &r : result.responses) {
        const QString hex = toHex(r.data);
        for (const QString &prefix : prefixes)
            anyPrefix = anyPrefix || hex.startsWith(prefix);
        anyContains = anyContains || hex.contains(contains);
        if (!notContains.isEmpty() && hex.contains(notContains))
            ok = false;
    }
    ok = ok && anyPrefix && anyContains;
    if (step.value(QLatin1String("expectNoResponse")).toBool())
        ok = false;
    if (ok)
        pass(received);
    else
        fail(QStringLiteral("Unexpected response: %1").arg(received));
}

void ScenarioRunner::unlock(const QString &ecuName)
{
    const quint32 id = DiagnosticTester::requestIdForEcu(ecuName);
    if (id == 0 || id == DiagId::Functional) {
        fail(QStringLiteral("unlock: unknown ECU '%1'").arg(ecuName));
        return;
    }
    add(ScenarioLogEntry::Level::Action,
        QStringLiteral("%1: extended session + security access").arg(ecuName));
    m_wait = Wait::Diag;
    const int generation = m_generation;
    DiagnosticTester &tester = m_sim.tester();
    tester.request(id, fromHex(QStringLiteral("1003")));
    tester.request(id, fromHex(QStringLiteral("2701")), [this, id, generation, ecuName](const DiagResult &seedResult) {
        if (generation != m_generation)
            return;
        const DiagResponse *r = seedResult.positive();
        if (!r || r->data.size() < 6) {
            fail(QStringLiteral("%1: no seed received").arg(ecuName));
            diagDone();
            return;
        }
        quint32 seed = 0;
        for (int i = 2; i < 6; ++i)
            seed = (seed << 8) | static_cast<quint8>(r->data[i]);
        const quint32 key = securityKeyFromSeed(seed);
        QByteArray keyRequest = fromHex(QStringLiteral("2702"));
        for (int shift = 24; shift >= 0; shift -= 8)
            keyRequest.append(static_cast<char>((key >> shift) & 0xFF));
        m_sim.tester().request(id, keyRequest, [this, generation, ecuName](const DiagResult &keyResult) {
            if (generation != m_generation)
                return;
            if (keyResult.positive())
                pass(QStringLiteral("%1 unlocked").arg(ecuName));
            else
                fail(QStringLiteral("%1: security access failed").arg(ecuName));
            diagDone();
        });
    });
}

} // namespace ecusim
