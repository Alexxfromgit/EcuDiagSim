#include "AppController.h"

#include "sim/ScenarioRunner.h"
#include "vehicle/VehicleProfile.h"

#include <QDateTime>
#include <QEventLoop>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QUrl>

#include <algorithm>
#include <utility>
#include <cmath>

using namespace ecusim;

namespace {
constexpr int kTimerMs = 16;
constexpr int kMaxStepsPerTick = 400;

bool sameInputs(const DriverInputs &a, const DriverInputs &b)
{
    return a.ignition == b.ignition && a.throttlePedal == b.throttlePedal && a.brakePedal == b.brakePedal
        && a.selector == b.selector && a.headlamps == b.headlamps && a.highBeam == b.highBeam
        && a.turnLeft == b.turnLeft && a.turnRight == b.turnRight && a.hazard == b.hazard
        && a.doorLock == b.doorLock && a.doorAjar == b.doorAjar && a.parkBrake == b.parkBrake
        && a.seatBelt == b.seatBelt && a.steering == b.steering && a.surface == b.surface
        && a.manualGear == b.manualGear && a.clutch == b.clutch && a.rearBrake == b.rearBrake
        && a.sideStand == b.sideStand && a.engineStop == b.engineStop && a.tippedOver == b.tippedOver;
}

/// Identifies the set of active faults, so a fault swapped for another one by a scenario
/// (same count, different content) still refreshes the views.
QString faultSignature(const Simulation &sim)
{
    QString s;
    for (const ActiveFault &f : sim.activeFaults())
        s += f.targetId + QLatin1Char(':') + faultTypeName(f.fault.type) + QLatin1Char(':')
            + (f.fault.hasP1 ? QString::number(f.fault.p1) : QString()) + QLatin1Char(':')
            + QString::number(f.fault.p2) + QLatin1Char(';');
    s += sim.electrical().blownFuses().join(QLatin1Char('|'));
    return s;
}

/// Lesson file "equipment" array -> [{id, name}] for the lesson cards.
QVariantList equipmentNames(const QJsonArray &ids)
{
    QVariantList list;
    for (const QJsonValue &v : ids) {
        const std::optional<Equipment> item = VehicleConfig::fromId(v.toString());
        const EquipmentInfo *info = item ? VehicleConfig::info(*item) : nullptr;
        list.append(QVariantMap{{QStringLiteral("id"), info ? info->id : v.toString()},
            {QStringLiteral("name"), info ? info->name : v.toString()}});
    }
    return list;
}

QString circuitText(CircuitState c)
{
    switch (c) {
    case CircuitState::Open: return QStringLiteral("open");
    case CircuitState::ShortGround: return QStringLiteral("short to ground");
    case CircuitState::ShortBattery: return QStringLiteral("short to battery");
    default: return QStringLiteral("ok");
    }
}
} // namespace

AppController::AppController(QObject *parent)
    : QObject(parent)
    , m_addons(AddonRegistry::defaultDirectory(), QStringLiteral(ECUSIM_VERSION), this)
    , m_trace(new TraceModel(this))
    , m_scanner(new ScannerViewModel(this))
    , m_updates(new UpdateService(this))
{
    // Add-ons are verified in the background: the saved add-on vehicle is selected once found.
    const QString saved = QSettings().value(QLatin1String(kVehicleKey), QStringLiteral("sedan")).toString();
    if (saved != QLatin1String("sedan") && AddonRegistry::validId(saved))
        m_pendingVehicleId = saved;
    m_userConfig = configurationFor(m_vehicleId);
    // The app opens paused unless the user asked otherwise: nothing moves before "Run".
    m_running = startOnLaunch();
    m_speed = defaultSpeed();
    createSimulation(m_userConfig);
    connect(&m_addons, &AddonRegistry::changed, this, &AppController::addonsUpdated);

    const QDir dir(QStringLiteral(":/ecusim/scenarios"));
    for (const QString &file : dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
        QFile f(dir.filePath(file));
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        m_builtinLessons.append(QVariantMap{{QStringLiteral("path"), dir.filePath(file)},
            {QStringLiteral("simulations"), ScenarioRunner::lessonSimulations(o)},
            {QStringLiteral("name"), o.value(QLatin1String("name")).toString(file)},
            {QStringLiteral("description"), o.value(QLatin1String("description")).toString()},
            {QStringLiteral("lesson"), o.value(QLatin1String("lesson")).toString()},
            {QStringLiteral("level"), o.value(QLatin1String("level")).toString()},
            {QStringLiteral("topics"), o.value(QLatin1String("topics")).toVariant()},
            {QStringLiteral("equipment"), equipmentNames(o.value(QLatin1String("equipment")).toArray())},
            {QStringLiteral("steps"), o.value(QLatin1String("steps")).toArray().size()}});
    }
    checkBuiltinLessons();

    connect(this, &AppController::equipmentChanged, this, [this] { m_faultTargetsValid = false; });

    m_timer.setInterval(kTimerMs);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &AppController::onTimer);
    m_clock.start();
    m_timer.start();
    m_updates->checkOnStartup();
}

AppController::~AppController()
{
    // The check runs on copies; stop it at the next lesson rather than finishing it for nobody.
    if (m_lessonCheckCancel)
        m_lessonCheckCancel->store(true);
}

bool AppController::isBuiltinLesson(const QString &path) const
{
    return std::any_of(m_builtinLessons.cbegin(), m_builtinLessons.cend(),
        [&path](const QVariant &v) { return v.toMap().value(QStringLiteral("path")).toString() == path; });
}

void AppController::checkBuiltinLessons()
{
    if (m_lessonCheckCancel)
        m_lessonCheckCancel->store(true);
    m_lessonCheckCancel.reset();
    m_profileLessons.clear();
    // The built-in lessons are written and tested for the generic vehicles. A profile that only
    // places markers keeps their physics. With different parameters or wiring, run each lesson
    // exactly as runScenario() would: this configuration plus the lesson's equipment.
    const auto profile = m_userConfig.profile();
    m_lessonFilter = profile && (profile->document.contains(QStringLiteral("electrical"))
        || !(profile->parameters == VehicleParameters::of(m_userConfig.kind())));
    m_lessonCheckPending = m_lessonFilter;
    if (m_lessonFilter) {
        const QString kind = VehicleConfig::kindId(m_userConfig.kind());
        const QStringList available = availableEquipment();
        QList<std::pair<QString, QByteArray>> lessons;
        for (const QVariant &v : std::as_const(m_builtinLessons)) {
            const QString path = v.toMap().value(QStringLiteral("path")).toString();
            if (!v.toMap().value(QStringLiteral("simulations")).toStringList().contains(kind))
                continue;
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly))
                continue;
            const QByteArray json = file.readAll();
            const QJsonArray needed = QJsonDocument::fromJson(json).object().value(QLatin1String("equipment")).toArray();
            if (std::all_of(needed.cbegin(), needed.cend(), [&](const QJsonValue &e) { return available.contains(e.toString()); }))
                lessons.append({path, json});
        }
        auto cancel = std::make_shared<std::atomic_bool>(false);
        m_lessonCheckCancel = cancel;
        ScenarioRunner::passingLessons(m_userConfig, std::move(lessons), cancel)
            .then(this, [this, cancel](const QStringList &passed) {
                if (cancel != m_lessonCheckCancel)
                    return; // superseded by a later vehicle or equipment choice
                m_profileLessons = QSet<QString>(passed.cbegin(), passed.cend());
                m_lessonCheckPending = false;
                emit scenariosChanged();
            });
    }
    emit scenariosChanged();
}

bool AppController::runStartupScenario(const QString &value, int timeoutMs)
{
    bool isNumber = false;
    const int number = value.toInt(&isNumber);
    // Numbered selections use the final list. Explicit bundled paths need the same check.
    if ((isNumber || isBuiltinLesson(value)) && !waitForLessonCheck(timeoutMs)) {
        setMessage(QStringLiteral("The lessons for this vehicle are still being checked; choose one in the Lessons tab."));
        return false;
    }
    if (isNumber) {
        const QVariantList list = scenarios();
        if (number < 1 || number > list.size()) {
            setMessage(QStringLiteral("No lesson number %1: %2 lessons are available for %3.")
                           .arg(number).arg(list.size()).arg(vehicleName()));
            return false;
        }
        runScenario(list.at(number - 1).toMap().value(QStringLiteral("path")).toString());
    } else {
        runScenario(value);
    }
    return m_sim->scenario().state() == ScenarioRunner::State::Running;
}

bool AppController::waitForLessonCheck(int timeoutMs)
{
    if (!m_lessonCheckPending || timeoutMs <= 0)
        return !m_lessonCheckPending;

    QEventLoop loop;
    QTimer deadline;
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(this, &AppController::scenariosChanged, &loop, [&] {
        if (!m_lessonCheckPending)
            loop.quit();
    });
    deadline.start(timeoutMs);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    return !m_lessonCheckPending;
}

void AppController::createSimulation(const VehicleConfig &config)
{
    m_vehicleFrameCounts.clear();
    m_faultTargetsValid = false;
    m_vehicleProfileValid = false;
    m_vehicleProfileJsonValid = false;
    m_sim = std::make_unique<Simulation>(config);
    m_trace->setDatabase(&m_sim->dbc());
    m_sim->bus().addListener([this](const BusFrame &frame) {
        m_trace->append(frame);
        ++m_vehicleFrameCounts[frame.sender];
    });
    m_sim->tester().onResult = [this](const DiagResult &result) { m_scanner->onResult(result); };
    m_sim->scenario().onLog = [this](const ScenarioLogEntry &entry) {
        static const char *kLevels[] = {"info", "action", "pass", "fail"};
        m_scenarioLog.append(QVariantMap{
            {QStringLiteral("time"), QString::number(static_cast<double>(entry.timeMs) / 1000.0, 'f', 2)},
            {QStringLiteral("level"), QString::fromLatin1(kLevels[static_cast<int>(entry.level)])},
            {QStringLiteral("text"), entry.text}});
        if (m_sim->scenario().finished())
            setMessage(QStringLiteral("Lesson finished: %1 - %2").arg(m_sim->scenario().name(), entry.text));
        emit scenarioChanged();
    };
    m_lastFrameCount = 0;
    m_lastRateSimMs = 0;
    m_lastFaults.clear();
    m_lastInputs = m_sim->driver();
}

void AppController::reset()
{
    rebuild(m_userConfig);
}

void AppController::rebuild(const VehicleConfig &config)
{
    const bool equipmentDiffers = config != m_sim->config();
    m_scenarioLog.clear();
    m_trace->clear();
    createSimulation(config);
    m_scanner->simulationReset();
    m_debtMs = 0.0;
    setMessage(QStringLiteral("Simulation reset"));
    emit inputsChanged();
    emit faultsChanged();
    emit scenarioChanged();
    emit frameUpdated();
    emit slowUpdated();
    if (equipmentDiffers)
        emit equipmentChanged();
}

void AppController::setMessage(const QString &text)
{
    m_message = text;
    emit messageChanged();
}

// --- settings -------------------------------------------------------------------

bool AppController::startOnLaunch() const
{
    return QSettings().value(QLatin1String(kStartOnLaunchKey), false).toBool();
}

void AppController::setStartOnLaunch(bool on)
{
    if (on == startOnLaunch())
        return;
    QSettings().setValue(QLatin1String(kStartOnLaunchKey), on);
    emit settingsChanged();
}

double AppController::defaultSpeed() const
{
    return std::clamp(QSettings().value(QLatin1String(kDefaultSpeedKey), 1.0).toDouble(), 0.1, 20.0);
}

void AppController::setDefaultSpeed(double factor)
{
    factor = std::clamp(factor, 0.1, 20.0);
    if (qFuzzyCompare(factor, defaultSpeed()))
        return;
    QSettings().setValue(QLatin1String(kDefaultSpeedKey), factor);
    emit settingsChanged();
}

bool AppController::reducedMotion() const
{
    return QSettings().value(QLatin1String(kReducedMotionKey), false).toBool();
}

void AppController::setReducedMotion(bool on)
{
    if (on == reducedMotion())
        return;
    QSettings().setValue(QLatin1String(kReducedMotionKey), on);
    emit settingsChanged();
}

// --- equipment ------------------------------------------------------------------

QVariantList AppController::equipmentCatalog() const
{
    QVariantList list;
    const QStringList available = availableEquipment();
    const QVariantList lessonList = scenarios();
    for (const EquipmentInfo &e : VehicleConfig::catalog()) {
        if (!m_userConfig.supports(e.item) || !available.contains(e.id))
            continue;
        QStringList lessons;
        for (const QVariant &v : lessonList) {
            const QVariantMap s = v.toMap();
            for (const QVariant &item : s.value(QStringLiteral("equipment")).toList())
                if (item.toMap().value(QStringLiteral("id")).toString() == e.id)
                    lessons << s.value(QStringLiteral("name")).toString();
        }
        list.append(QVariantMap{{QStringLiteral("id"), e.id},
            {QStringLiteral("name"), e.name},
            {QStringLiteral("description"), e.description},
            {QStringLiteral("adds"), e.adds},
            {QStringLiteral("implemented"), e.implemented},
            {QStringLiteral("lessons"), lessons}});
    }
    return list;
}

void AppController::setEquipment(const QStringList &ids)
{
    const QStringList available = availableEquipment();
    QStringList accepted;
    for (const auto &id : ids)
        if (available.contains(id))
            accepted.append(id);
    VehicleConfig config = VehicleConfig::fromIds(accepted);
    config.setKind(m_userConfig.kind());
    config.setProfile(m_userConfig.profile());
    QSettings().setValue(equipmentSettingsKey(), config.ids());
    const bool choiceChanged = config != m_userConfig;
    m_userConfig = config;
    if (choiceChanged)
        checkBuiltinLessons(); // the lessons run with this equipment
    if (!choiceChanged && m_sim->config() == config)
        return;
    rebuild(config);
    emit equipmentChanged(); // the user's choice changed even when the vehicle already had it
    setMessage(config.isEmpty() ? QStringLiteral("New vehicle with the base equipment")
                                : QStringLiteral("New vehicle with: ") + config.ids().join(QStringLiteral(", ")));
}

// --- time ---------------------------------------------------------------------

void AppController::setRunning(bool running)
{
    if (m_running == running)
        return;
    m_running = running;
    m_debtMs = 0.0;
    emit runningChanged();
}

void AppController::setSpeedFactor(double factor)
{
    factor = std::clamp(factor, 0.1, 20.0);
    if (qFuzzyCompare(factor, m_speed))
        return;
    m_speed = factor;
    emit speedFactorChanged();
}

void AppController::advance(int steps)
{
    for (int i = 0; i < steps; ++i)
        m_sim->step();
}

void AppController::step(int milliseconds)
{
    setRunning(false);
    advance(std::clamp(milliseconds, 1, 10000));
    m_trace->flush();
    if (const QString signature = faultSignature(*m_sim); signature != m_lastFaults) {
        m_lastFaults = signature;
        emit faultsChanged();
    }
    emit frameUpdated();
    emit slowUpdated();
}

void AppController::onTimer()
{
    const double elapsed = std::min<double>(static_cast<double>(m_clock.restart()), 100.0);
    if (m_running) {
        m_debtMs += elapsed * m_speed;
        const int steps = std::min(static_cast<int>(m_debtMs), kMaxStepsPerTick);
        m_debtMs -= steps;
        if (m_debtMs > kMaxStepsPerTick)
            m_debtMs = 0.0; // the machine cannot keep up: drop the backlog instead of spiralling
        advance(steps);
    }

    ++m_slowCounter;
    if (m_slowCounter % 2 == 0)
        m_trace->flush();
    emit frameUpdated();

    if (m_slowCounter % 12 == 0) {
        m_scanner->updateSessionState();
        const qint64 nowMs = m_sim->nowMs();
        if (nowMs > m_lastRateSimMs) {
            m_frameRate = static_cast<double>(m_sim->bus().frameCount() - m_lastFrameCount) * 1000.0
                / static_cast<double>(nowMs - m_lastRateSimMs);
            m_lastFrameCount = m_sim->bus().frameCount();
            m_lastRateSimMs = nowMs;
        }
        // Scenarios change inputs and faults behind the UI's back.
        if (!sameInputs(m_lastInputs, m_sim->driver())) {
            m_lastInputs = m_sim->driver();
            emit inputsChanged();
        }
        if (const QString signature = faultSignature(*m_sim); signature != m_lastFaults) {
            m_lastFaults = signature;
            emit faultsChanged();
        }
        emit slowUpdated();
    }
    if (m_slowCounter % 30 == 0 && m_running)
        m_scanner->poll();
}

// --- driver inputs ------------------------------------------------------------

void AppController::setIgnition(int on)
{
    m_sim->driver().ignition = on ? Ignition::On : Ignition::Off;
    emit inputsChanged();
}

void AppController::startEngine()
{
    m_sim->requestEngineStart();
    emit inputsChanged();
}

void AppController::setThrottle(double percent)
{
    m_sim->driver().throttlePedal = std::clamp(percent, 0.0, 100.0) / 100.0;
    emit inputsChanged();
}

void AppController::setBrake(double percent)
{
    m_sim->driver().brakePedal = std::clamp(percent, 0.0, 100.0) / 100.0;
    emit inputsChanged();
}

void AppController::setSelector(int position)
{
    const auto selector = static_cast<Selector>(std::clamp(position, 0, 3));
    if (manualTransmission() || (selector == Selector::R && !reverseGear()))
        return;
    m_sim->driver().selector = selector;
    emit inputsChanged();
}

void AppController::setHeadlamps(int mode)
{
    m_sim->driver().headlamps = std::clamp(mode, 0, 2);
    emit inputsChanged();
}

void AppController::setHighBeam(bool on)
{
    m_sim->driver().highBeam = on;
    emit inputsChanged();
}

void AppController::setTurnLeft(bool on)
{
    m_sim->driver().turnLeft = on;
    if (on)
        m_sim->driver().turnRight = false;
    emit inputsChanged();
}

void AppController::setTurnRight(bool on)
{
    m_sim->driver().turnRight = on;
    if (on)
        m_sim->driver().turnLeft = false;
    emit inputsChanged();
}

void AppController::setHazard(bool on)
{
    m_sim->driver().hazard = on;
    emit inputsChanged();
}

void AppController::setDoorLock(bool on)
{
    m_sim->driver().doorLock = on;
    emit inputsChanged();
}

void AppController::setDoor(int index, bool ajar)
{
    if (index < 0 || index > 3)
        return;
    m_sim->driver().doorAjar[static_cast<size_t>(index)] = ajar;
    emit inputsChanged();
}

void AppController::setParkBrake(bool on)
{
    m_sim->driver().parkBrake = on;
    emit inputsChanged();
}

void AppController::setSeatBelt(bool on)
{
    m_sim->driver().seatBelt = on;
    emit inputsChanged();
}

void AppController::setSteering(double degrees)
{
    m_sim->driver().steering = std::clamp(degrees, -steeringLock(), steeringLock());
    emit inputsChanged();
}

void AppController::setSurface(int surface)
{
    m_sim->driver().surface = std::clamp(surface, 0, 3);
    emit inputsChanged();
}

void AppController::crash()
{
    const double kph = m_sim->vehicle().speedKph();
    m_sim->crash();
    setMessage(QStringLiteral("Frontal crash at %1 km/h").arg(kph, 0, 'f', 0));
    emit frameUpdated(); // the car stands at once, also while paused
}

void AppController::replaceAirbags()
{
    m_sim->replaceAirbags();
    setMessage(QStringLiteral("New airbags fitted"));
    emit frameUpdated(); // the cushions and the button change at once, also while paused
}

void AppController::refuel(double litres)
{
    VehicleModel &v = m_sim->vehicle();
    v.setFuelLevel(litres < 0.0 ? v.tankLitres() : litres);
    setMessage(QStringLiteral("Tank filled to %1 l").arg(v.fuelLevel(), 0, 'f', 1));
    emit frameUpdated(); // the tank is plant state: show it at once, also while paused
}

void AppController::resetTrip()
{
    m_sim->ipc().resetTrip();
    setMessage(QStringLiteral("Trip computer reset"));
}

QVariantList AppController::doors() const
{
    QVariantList list;
    for (bool ajar : m_sim->driver().doorAjar)
        list.append(ajar);
    return list;
}

// --- state for the views --------------------------------------------------------

QVariantMap AppController::cluster() const
{
    const ClusterState &c = m_sim->ipc().state();
    static const char *kSelector[] = {"P", "R", "N", "D"};
    QString gear = QString::fromLatin1(kSelector[std::clamp(c.selector, 0, 3)]);
    if (c.selector == 3 && c.gear >= 1 && c.gear <= 6)
        gear += QString::number(c.gear);
    if (manualTransmission()) // the ECM reports reverse as gear 7, as the automatic does; 15 invalid
        gear = c.gear == 7 ? QStringLiteral("R") : c.gear == 0 ? QStringLiteral("N")
            : c.gear >= 1 && c.gear <= 6 ? QString::number(c.gear) : QString();
    return {{QStringLiteral("powered"), c.powered},
        {QStringLiteral("speed"), c.speedKph},
        {QStringLiteral("rpm"), c.rpm},
        {QStringLiteral("coolant"), c.coolantTemp},
        {QStringLiteral("voltage"), c.batteryVoltage},
        {QStringLiteral("gear"), c.powered ? gear : QString()},
        {QStringLiteral("mil"), c.mil},
        {QStringLiteral("milFlash"), c.milFlash},
        {QStringLiteral("tpms"), c.tpms},
        {QStringLiteral("airbag"), c.airbag},
        {QStringLiteral("esc"), c.esc},
        {QStringLiteral("seatBelt"), c.seatBelt},
        {QStringLiteral("tpmsFlash"), c.tpmsFlash},
        {QStringLiteral("abs"), c.abs},
        {QStringLiteral("tcs"), c.tcs},
        {QStringLiteral("battery"), c.battery},
        {QStringLiteral("coolantWarn"), c.coolantWarn},
        {QStringLiteral("transFault"), c.transFault},
        {QStringLiteral("turnLeft"), c.turnLeft},
        {QStringLiteral("turnRight"), c.turnRight},
        {QStringLiteral("lowBeam"), c.lowBeam},
        {QStringLiteral("highBeam"), c.highBeam},
        {QStringLiteral("doorAjar"), c.doorAjar},
        {QStringLiteral("lampFault"), c.lampFault},
        {QStringLiteral("oilWarn"), c.oilWarn},
        {QStringLiteral("lowFuel"), c.lowFuel},
        {QStringLiteral("parkBrake"), c.parkBrake},
        {QStringLiteral("parkBrakeWarn"), c.parkBrakeWarn},
        {QStringLiteral("fuelLevel"), c.fuelLevel},
        {QStringLiteral("fuelValid"), c.fuelValid},
        {QStringLiteral("fuelRate"), c.fuelRate},
        {QStringLiteral("consumption"), c.consumption},
        {QStringLiteral("averageConsumption"), c.averageConsumption},
        {QStringLiteral("range"), c.rangeKm},
        {QStringLiteral("tankLitres"), m_sim->vehicle().tankLitres()},
        {QStringLiteral("redline"), m_sim->vehicle().redlineRpm()}};
}

bool AppController::electricalFitted() const
{
    return m_sim->electrical().fitted();
}

QVariant AppController::electricalBranch(const QString &id) const
{
    const QVariantMap branch = m_sim->electrical().branchSnapshot(id);
    return branch.isEmpty() ? QVariant() : QVariant(branch);
}

QVariantMap AppController::vehicleProfile() const
{
    if (!m_vehicleProfileValid) {
        const auto profile = m_sim->config().profile();
        m_vehicleProfile = profile ? profile->document.toVariantMap() : QVariantMap();
        m_vehicleProfileValid = true;
    }
    return m_vehicleProfile;
}

QString AppController::vehicleProfileJson() const
{
    if (!m_vehicleProfileJsonValid) {
        const auto profile = m_sim->config().profile();
        m_vehicleProfileJson = profile ? QString::fromUtf8(QJsonDocument(profile->document).toJson(QJsonDocument::Compact))
                                       : QString();
        m_vehicleProfileJsonValid = true;
    }
    return m_vehicleProfileJson;
}

// Emitted on every frame and read by several views: keep it small. The profile and the circuit
// snapshot have their own properties (vehicleProfile, electrical).
QVariantMap AppController::vehicle() const
{
    const VehicleModel &v = m_sim->vehicle();
    const Bcm &bcm = m_sim->bcm();
    const bool lowLeftBulbOpen = bcm.lowLeftBulbOpen();
    QVariantMap transmittedFrames;
    for (auto it = m_vehicleFrameCounts.cbegin(); it != m_vehicleFrameCounts.cend(); ++it)
        transmittedFrames.insert(it.key(), QVariant::fromValue(it.value()));
    const auto squibCircuit = [&v](int index) {
        const double resistance = v.squibResistance(index);
        return resistance > 4.0 ? QStringLiteral("open")
            : resistance < 1.0 ? QStringLiteral("short_gnd") : QStringLiteral("ok");
    };
    // Read the physical circuit, including a deployed squib, rather than a translated fault label.
    const QVariantMap componentCircuits{{QStringLiteral("airbag_driver"), squibCircuit(0)},
        {QStringLiteral("airbag_passenger"), squibCircuit(1)},
        {QStringLiteral("belt_switch"), v.beltSwitchOpen ? QStringLiteral("open") : QStringLiteral("ok")},
        {QStringLiteral("bulb_low_left"), lowLeftBulbOpen ? QStringLiteral("open") : QStringLiteral("ok")}};
    return {{QStringLiteral("id"), m_vehicleId}, {QStringLiteral("simulation"), simulation()},
        {QStringLiteral("name"), vehicleName()},
        {QStringLiteral("lengthM"), v.params().lengthM},
        {QStringLiteral("gearCount"), v.params().gearCount},
        {QStringLiteral("manual"), manualTransmission()}, {QStringLiteral("motorcycle"), motorcycle()},
        {QStringLiteral("manualGear"), manualGear()}, {QStringLiteral("clutch"), clutch()},
        {QStringLiteral("sideStand"), sideStand()}, {QStringLiteral("engineStop"), engineStop()},
        {QStringLiteral("tippedOver"), tippedOver()}, {QStringLiteral("starterAllowed"), v.starterAllowed},
        {QStringLiteral("runAllowed"), v.runAllowed}, {QStringLiteral("rearBrake"), rearBrake()},
        {QStringLiteral("speed"), v.speedKph()},
        {QStringLiteral("velocity"), v.velocityKph()},
        {QStringLiteral("rpm"), v.engineRpm()},
        {QStringLiteral("engineRunning"), v.engineRunning()},
        {QStringLiteral("cranking"), v.starterEngaged()},
        {QStringLiteral("coolant"), v.coolantTemp()},
        {QStringLiteral("transTemp"), v.transTemp()},
        {QStringLiteral("voltage"), v.batteryVoltage()},
        {QStringLiteral("throttle"), v.throttlePos() * 100.0},
        {QStringLiteral("gear"), v.engagedGear()},
        {QStringLiteral("brake"), m_sim->driver().brakePedal},
        {QStringLiteral("parkBrake"), v.parkBrakeApplied()},
        {QStringLiteral("fuel"), v.fuelLevel()},
        {QStringLiteral("lowFuelThreshold"), v.params().lowFuelL},
        {QStringLiteral("fuelRate"), v.fuelRateLph()},
        {QStringLiteral("oilPressure"), v.oilPressureBar()},
        {QStringLiteral("airbagFired"), QVariantList{v.airbagFired[0], v.airbagFired[1]}},
        {QStringLiteral("wheels"), QVariantList{v.wheelSpeedKph(0), v.wheelSpeedKph(1), v.wheelSpeedKph(2), v.wheelSpeedKph(3)}},
        {QStringLiteral("wheelLocked"), QVariantList{v.wheelLocked(0), v.wheelLocked(1), v.wheelLocked(2), v.wheelLocked(3)}},
        {QStringLiteral("roadWheelAngle"), v.roadWheelAngle()},
        {QStringLiteral("yawRate"), v.yawRate()},
        {QStringLiteral("surface"), m_sim->driver().surface},
        {QStringLiteral("absActive"), m_sim->abs().absActive()},
        {QStringLiteral("tyres"), QVariantList{v.tyrePressureCold(0), v.tyrePressureCold(1), v.tyrePressureCold(2),
                                      v.tyrePressureCold(3)}},
        {QStringLiteral("ignition"), m_sim->driver().ignition != Ignition::Off},
        {QStringLiteral("selector"), static_cast<int>(m_sim->driver().selector)},
        {QStringLiteral("doors"), doors()},
        {QStringLiteral("seatBelt"), m_sim->driver().seatBelt},
        {QStringLiteral("steering"), m_sim->driver().steering},
        {QStringLiteral("braking"), m_sim->driver().brakePedal > 0.02},
        {QStringLiteral("reversing"), m_sim->driver().ignition != Ignition::Off && m_sim->driver().selector == Selector::R},
        {QStringLiteral("transmittedFrames"), transmittedFrames},
        {QStringLiteral("componentCircuits"), componentCircuits},
        {QStringLiteral("lowBeam"), bcm.lowBeamOn()},
        {QStringLiteral("highBeam"), bcm.highBeamOn()},
        {QStringLiteral("lowBeamLeft"), bcm.lowLeftLampOn()},
        {QStringLiteral("lowBeamRight"), bcm.lowRightLampOn()},
        {QStringLiteral("highBeamLeft"), bcm.highLeftLampOn()},
        {QStringLiteral("highBeamRight"), bcm.highRightLampOn()},
        {QStringLiteral("parkLamps"), bcm.parkingLampsLit()},
        {QStringLiteral("parkLeft"), bcm.parkingLeftLampOn()},
        {QStringLiteral("parkRight"), bcm.parkingRightLampOn()},
        {QStringLiteral("tailLamps"), bcm.tailLampsOn()},
        {QStringLiteral("turnLeftLamp"), bcm.turnLeftLampOn()},
        {QStringLiteral("turnRightLamp"), bcm.turnRightLampOn()},
        {QStringLiteral("bulbLowLeftOpen"), lowLeftBulbOpen},
        {QStringLiteral("locked"), m_sim->bcm().doorsLocked()},
        {QStringLiteral("doorsLocked"), m_sim->bcm().doorsLocked()},
        {QStringLiteral("busLoad"), m_sim->bus().busLoad()},
        {QStringLiteral("busFailure"), m_sim->bus().busFailure()}};
}

QVariantList AppController::ecus() const
{
    QVariantList list;
    for (Ecu *e : m_sim->ecus()) {
        int confirmed = 0;
        bool active = false;
        for (const DtcEntry &d : e->dtcs().entries()) {
            confirmed += (d.status & DtcStatus::Confirmed) ? 1 : 0;
            active = active || (d.status & DtcStatus::TestFailed);
        }
        QString state = QStringLiteral("ok");
        if (e->powerFault())
            state = QStringLiteral("nopower");
        else if (!e->awake())
            state = QStringLiteral("sleep");
        else if (e->busOff())
            state = QStringLiteral("busoff");
        else if (active)
            state = QStringLiteral("fault");
        else if (e->dtcs().storedCount() > 0)
            state = QStringLiteral("stored");
        list.append(QVariantMap{{QStringLiteral("name"), e->identity().name},
            {QStringLiteral("description"), e->identity().description},
            {QStringLiteral("state"), state},
            {QStringLiteral("dtcCount"), e->dtcs().storedCount()},
            {QStringLiteral("confirmed"), confirmed},
            {QStringLiteral("hasDiag"), e->identity().requestId != 0},
            // scan tool target index: physical request IDs count up from 0x7E0
            {QStringLiteral("diagIndex"), e->identity().requestId != 0
                    ? static_cast<int>(e->identity().requestId) - static_cast<int>(DiagId::EcmRequest) : -1}});
    }
    return list;
}

QStringList AppController::sensorIds() const
{
    QStringList ids;
    for (Sensor *s : m_sim->sensors().all())
        ids << s->config().id;
    return ids;
}

QVariantList AppController::sensors() const
{
    QVariantList list;
    for (Sensor *s : m_sim->sensors().all()) {
        const Sensor::Config &c = s->config();
        list.append(QVariantMap{{QStringLiteral("id"), c.id},
            {QStringLiteral("name"), c.name},
            {QStringLiteral("shortName"), c.shortName.isEmpty() ? c.name : c.shortName},
            {QStringLiteral("label"), c.label},
            {QStringLiteral("unit"), c.unit},
            {QStringLiteral("ecu"), c.ecu},
            {QStringLiteral("digital"), c.digital},
            {QStringLiteral("value"), s->value()},
            {QStringLiteral("trueValue"), s->trueValue()},
            {QStringLiteral("voltage"), s->voltage()},
            {QStringLiteral("circuit"), circuitText(s->circuit())},
            {QStringLiteral("faulted"), s->fault().type != FaultType::None},
            {QStringLiteral("fault"), s->fault().type == FaultType::None ? QString() : faultTypeLabel(s->fault().type)}});
    }
    return list;
}

QVariantMap AppController::electrical() const
{
    QVariantMap snapshot = m_sim->electrical().snapshot();
    if (m_sim->battery())
        snapshot.insert(QStringLiteral("battery"), electricalBattery());
    return snapshot;
}

QVariantMap AppController::electricalBattery() const
{
    QVariantMap state = m_sim->electrical().batterySnapshot();
    if (const LeadAcidBattery *battery = m_sim->battery()) {
        state.insert(QStringLiteral("soc"), battery->soc());
        state.insert(QStringLiteral("restV"), battery->openCircuitV());
        state.insert(QStringLiteral("polarizationV"), battery->polarizationV());
    }
    return state;
}

QVariantMap AppController::measureVoltage(const QString &positive, const QString &negative) const
{
    const auto value = m_sim->electrical().voltage(positive, negative);
    return {{QStringLiteral("known"), value.has_value()},
        {QStringLiteral("volts"), value ? QVariant(*value) : QVariant()}};
}

// --- faults -----------------------------------------------------------------------

QVariantList AppController::faultTargets() const
{
    if (m_faultTargetsValid)
        return m_faultTargets;
    static const char *kKinds[] = {"Sensors", "Components", "Control units", "Network"};
    QVariantList list;
    for (const FaultTarget &t : m_sim->faultTargets()) {
        QVariantList types;
        for (FaultType type : t.faultTypes)
            types.append(QVariantMap{{QStringLiteral("id"), faultTypeName(type)},
                {QStringLiteral("label"), faultTypeLabel(type)}});
        list.append(QVariantMap{{QStringLiteral("id"), t.id},
            {QStringLiteral("name"), t.name},
            {QStringLiteral("ecu"), t.ecu},
            {QStringLiteral("kind"), QString::fromLatin1(kKinds[static_cast<int>(t.kind)])},
            {QStringLiteral("unit"), t.unit},
            {QStringLiteral("label"), t.label},
            {QStringLiteral("types"), types}});
    }
    m_faultTargets = list;
    m_faultTargetsValid = true;
    return list;
}

QVariantList AppController::activeFaults() const
{
    QVariantList list;
    auto blownFuses = m_sim->electrical().blownFuses();
    for (const ActiveFault &f : m_sim->activeFaults()) {
        const FaultTarget *t = m_sim->faultTarget(f.targetId);
        QString detail;
        if (f.fault.hasP1)
            detail = QString::number(f.fault.p1);
        if (blownFuses.removeOne(f.targetId)) {
            if (!detail.isEmpty()) detail += QStringLiteral(" · ");
            detail += QStringLiteral("Fuse blown. Replace after repairing the short");
        }
        list.append(QVariantMap{{QStringLiteral("targetId"), f.targetId},
            {QStringLiteral("target"), t ? t->name : f.targetId},
            {QStringLiteral("type"), faultTypeLabel(f.fault.type)},
            {QStringLiteral("detail"), detail}});
    }
    for (const QString &id : blownFuses) {
        const auto *target = m_sim->faultTarget(id);
        list.append(QVariantMap{{"targetId", id}, {"target", target ? target->name : id},
            {"type", QStringLiteral("Fuse blown")}, {"detail", QStringLiteral("Replace after repairing the short")}});
    }
    return list;
}

bool AppController::injectFault(const QString &targetId, const QString &faultType, const QString &p1,
    const QString &p2)
{
    Fault fault;
    fault.type = faultTypeFromName(faultType);
    bool ok1 = false, ok2 = false;
    fault.p1 = p1.trimmed().replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok1);
    fault.p2 = p2.trimmed().replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok2);
    fault.hasP1 = ok1;
    if (!ok2)
        fault.p2 = 0.0;
    if (fault.type == FaultType::Intermittent && ok2)
        fault.p2 /= 100.0; // entered in percent
    const bool ok = m_sim->injectFault(targetId, fault);
    if (ok) {
        const FaultTarget *t = m_sim->faultTarget(targetId);
        setMessage(QStringLiteral("Fault injected: %1 - %2").arg(t ? t->name : targetId, faultTypeLabel(fault.type)));
    }
    m_lastFaults = faultSignature(*m_sim);
    emit faultsChanged();
    return ok;
}

void AppController::clearFault(const QString &targetId)
{
    m_sim->clearFault(targetId);
    m_lastFaults = faultSignature(*m_sim);
    emit faultsChanged();
}

void AppController::clearAllFaults()
{
    m_sim->clearAllFaults();
    m_lastFaults.clear();
    emit faultsChanged();
}

QString AppController::faultHint(const QString &targetId, const QString &faultType) const
{
    const FaultTarget *t = m_sim->faultTarget(targetId);
    const QString unit = t ? t->unit : QString();
    switch (faultTypeFromName(faultType)) {
    case FaultType::Stuck: return QStringLiteral("Output frozen. Value in %1 (empty = current value).").arg(unit);
    case FaultType::Offset: return QStringLiteral("Adds a constant error. Offset in %1.").arg(unit);
    case FaultType::Gain: return QStringLiteral("Scales the signal. Factor, e.g. 0.5 (empty = 0.5).");
    case FaultType::Noise: return QStringLiteral("Gaussian noise. Sigma in %1 (empty = 5 % of range).").arg(unit);
    case FaultType::OpenCircuit: return QStringLiteral("Broken wire or unplugged connector.");
    case FaultType::ShortToGround: return QStringLiteral("Signal wire touches chassis ground.");
    case FaultType::ShortToBattery: return QStringLiteral("Signal wire touches a supply voltage.");
    case FaultType::Intermittent:
        return QStringLiteral("Loose contact. Period in ms (empty = 400); second value = open time in % (empty = 50).");
    case FaultType::Erratic: return QStringLiteral("Random values across the whole measuring range.");
    case FaultType::Failure: return QStringLiteral("The component stops working.");
    case FaultType::PowerLoss: return QStringLiteral("Blown fuse: the control unit is dead and silent.");
    case FaultType::BusOff:
        return QStringLiteral("The control unit runs, but its CAN controller is off the bus: it neither sends nor receives.");
    case FaultType::FrozenCounter: return QStringLiteral("The sender task hangs: same alive counter in every frame.");
    case FaultType::BadChecksum: return QStringLiteral("Data corrupted between application and bus: CRC does not match.");
    case FaultType::BusShort: return QStringLiteral("CAN-H shorted to CAN-L: no frame gets through.");
    case FaultType::Leak:
        if (motorcycle()) return QStringLiteral("Slow puncture: about 0.6 bar/min. Tyre 1 front, 2 rear (empty = 1). Repair plugs and inflates it.");
        return QStringLiteral("A nail in the tread: the tyre loses about 0.6 bar a minute. Tyre 1 FL, 2 FR, 3 RL, 4 RR "
                              "(empty = 1). Repair = plugged and inflated.");
    case FaultType::Resistance:
        return QStringLiteral("Added series resistance in ohms (default 1). Inspect voltage drop under load; an unloaded wire can still read battery voltage.");
    case FaultType::Misfire:
        return QStringLiteral("A coil or plug fails: the cylinder does not fire. Cylinder 1–4 (empty = 3).");
    case FaultType::Unconfigured:
        return QStringLiteral("A new part is fitted, but its coding or adaptation is missing. Configure it with the "
                              "scan tool (Coding · 2E, Routines · 31). Repair puts the old part back.");
    default: return {};
    }
}

// --- scenarios, trace files -----------------------------------------------------------

QString AppController::scenarioState() const
{
    switch (m_sim->scenario().state()) {
    case ScenarioRunner::State::Running: return QStringLiteral("running");
    case ScenarioRunner::State::Passed: return QStringLiteral("passed");
    case ScenarioRunner::State::Failed: return QStringLiteral("failed");
    default: return QStringLiteral("idle");
    }
}

QString AppController::scenarioName() const
{
    return m_sim->scenario().state() == ScenarioRunner::State::Idle && m_scenarioLog.isEmpty()
        ? QString()
        : m_sim->scenario().name();
}

double AppController::scenarioProgress() const
{
    const ScenarioRunner &s = m_sim->scenario();
    return s.stepCount() > 0 ? static_cast<double>(s.stepIndex()) / s.stepCount() : 0.0;
}

void AppController::runScenario(const QString &path)
{
    QByteArray json;
    if (const auto *vehicle = m_addons.vehicle(m_vehicleId)) {
        const auto &lessons = vehicle->lessons;
        const auto lesson = std::find_if(lessons.cbegin(), lessons.cend(),
            [&path](const auto &entry) { return entry.path == path; });
        if (lesson != lessons.cend()) {
            const auto content = AddonRegistry::readVerified(path, lesson->sha256, addonlimits::kMaxJsonBytes);
            if (!content) {
                setMessage(QStringLiteral("The add-on lesson changed or is unreadable. Refresh add-ons in Settings."));
                return;
            }
            json = *content;
        }
    }
    // Built-in lessons and files chosen explicitly by the user have no package inventory.
    if (json.isEmpty()) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            setMessage(QStringLiteral("Scenario: cannot open %1: %2").arg(path, file.errorString()));
            return;
        }
        json = file.readAll();
    }
    // A built-in lesson for the generic vehicles runs on a profile only once it is known to pass.
    if (m_lessonFilter && isBuiltinLesson(path) && !m_profileLessons.contains(path)) {
        setMessage(m_lessonCheckPending
                ? QStringLiteral("Still checking which built-in lessons suit this vehicle. Try again in a moment.")
                : QStringLiteral("This built-in lesson was written for the generic vehicle; its checks do not hold for ")
                    + vehicleName() + QStringLiteral("."));
        return;
    }
    // A lesson always starts from a known state, with the equipment it needs fitted.
    const QJsonObject lesson = QJsonDocument::fromJson(json).object();
    // One rule for built-in, packaged and opened lesson files: the lesson lists the simulation.
    if (!ScenarioRunner::lessonSimulations(lesson).contains(simulation())) {
        setMessage(QStringLiteral("This lesson is for another kind of vehicle. Choose a lesson for ") + vehicleName());
        return;
    }
    const QJsonArray needed = lesson.value(QLatin1String("equipment")).toArray();
    const QStringList available = availableEquipment();
    for (const auto &equipment : needed) {
        if (!available.contains(equipment.toString())) {
            setMessage(QStringLiteral("This lesson requires equipment unavailable on the selected vehicle."));
            return;
        }
    }
    rebuild(m_userConfig.united(VehicleConfig::fromJson(needed)));
    QString error;
    if (!m_sim->scenario().loadJson(json, &error)) {
        setMessage(QStringLiteral("Scenario: ") + error);
        return;
    }
    m_sim->scenario().start();
    setRunning(true);
    setMessage(QStringLiteral("Lesson running: ") + m_sim->scenario().name());
    emit scenarioChanged();
}

void AppController::runScenarioFile(const QUrl &file)
{
    runScenario(file.isLocalFile() ? file.toLocalFile() : file.toString());
}

void AppController::stopScenario()
{
    m_sim->scenario().stop();
    emit scenarioChanged();
}

void AppController::saveTrace(const QUrl &file)
{
    const QString path = file.toLocalFile();
    QString error;
    const bool asc = path.endsWith(QLatin1String(".asc"), Qt::CaseInsensitive);
    const bool ok = asc ? m_sim->trace().saveAsc(path, QDateTime::currentDateTime(), &error)
                        : m_sim->trace().saveCandump(path, &error);
    setMessage(ok ? QStringLiteral("Trace saved: %1 (%2 frames, %3)")
                        .arg(path)
                        .arg(m_sim->trace().frames().size())
                        .arg(asc ? QLatin1String("Vector ASC") : QLatin1String("candump"))
                  : QStringLiteral("Cannot save trace: ") + error);
}

void AppController::loadReplay(const QUrl &file)
{
    QString error;
    const QList<BusFrame> frames = TraceRecorder::load(file.toLocalFile(), &error);
    if (frames.isEmpty()) {
        setMessage(QStringLiteral("Cannot replay: ") + error);
        return;
    }
    reset();
    m_sim->startReplay(frames);
    setRunning(true);
    const double seconds = static_cast<double>(frames.last().timeUs - frames.first().timeUs) / 1e6;
    setMessage(QStringLiteral("Replaying %1 frames (%2 s). The ECUs are switched off; the cluster shows the log.")
                   .arg(frames.size())
                   .arg(seconds, 0, 'f', 1));
    emit inputsChanged();
}

void AppController::stopReplay()
{
    m_sim->stopReplay();
    setMessage(QStringLiteral("Replay stopped"));
    emit slowUpdated();
}

QString AppController::equipmentSettingsKey() const
{
    return m_vehicleId == QLatin1String("sedan") ? QLatin1String(kEquipmentKey)
                                                 : QStringLiteral("vehicle/%1/equipment").arg(m_vehicleId);
}

QVariantList AppController::vehicleCatalog() const
{
    QVariantList list{QVariantMap{{QStringLiteral("id"), QStringLiteral("sedan")},
        {QStringLiteral("name"), QStringLiteral("Original sedan")},
        {QStringLiteral("description"), QStringLiteral("6-speed automatic · existing diagnostics")},
        {QStringLiteral("simulation"), VehicleConfig::kindId(VehicleKind::AutomaticCar)}}};
    for (const auto &addon : m_addons.addons())
        for (const auto &vehicle : addon.vehicles)
            list.append(QVariantMap{{QStringLiteral("id"), vehicle.id}, {QStringLiteral("name"), vehicle.name},
                {QStringLiteral("description"), vehicle.description}, {QStringLiteral("addon"), addon.name},
                {QStringLiteral("simulation"), VehicleConfig::kindId(vehicle.simulation)}});
    return list;
}

QStringList AppController::availableEquipment() const
{
    if (const auto *vehicle = m_addons.vehicle(m_vehicleId))
        return vehicle->equipmentOptions;
    QStringList ids;
    for (const auto &item : VehicleConfig::catalog())
        if (item.implemented && VehicleConfig::supports(m_userConfig.kind(), item.item))
            ids.append(item.id);
    return ids;
}

VehicleConfig AppController::configurationFor(const QString &id) const
{
    const auto *vehicle = m_addons.vehicle(id);
    const QString key = id == QLatin1String("sedan") ? QLatin1String(kEquipmentKey) : QStringLiteral("vehicle/%1/equipment").arg(id);
    const QStringList defaults = vehicle ? vehicle->defaultEquipment : QStringList();
    QStringList equipment = QSettings().value(key, defaults).toStringList();
    if (vehicle)
        equipment.removeIf([&](const auto &item) { return !vehicle->equipmentOptions.contains(item); });
    auto config = VehicleConfig::fromIds(equipment);
    config.setKind(vehicle ? vehicle->simulation : VehicleKind::AutomaticCar);
    if (vehicle) config.setProfile(vehicle->profile);
    return config;
}

QVariantList AppController::installedAddons() const
{
    QVariantList list;
    for (const auto &addon : m_addons.addons())
        list.append(QVariantMap{{QStringLiteral("id"), addon.id}, {QStringLiteral("name"), addon.name},
            {QStringLiteral("version"), addon.version}, {QStringLiteral("publisher"), addon.publisher},
            {QStringLiteral("description"), addon.description}, {QStringLiteral("license"), addon.license},
            {QStringLiteral("error"), addon.error},
            {QStringLiteral("active"), addon.valid()}, {QStringLiteral("vehicleCount"), addon.vehicles.size()}});
    return list;
}

QString AppController::addonLicenseText(const QString &id) const
{
    constexpr qint64 maxLicenseDisplayBytes = 1024 * 1024;
    for (const auto &addon : m_addons.addons()) {
        if (addon.id == id && addon.valid()) {
            const auto bytes = AddonRegistry::readVerified(addon.licenseFile, addon.licenseSha256, maxLicenseDisplayBytes);
            return bytes ? QString::fromUtf8(*bytes) : QString();
        }
    }
    return {};
}

void AppController::addonsUpdated()
{
    if (!m_pendingVehicleId.isEmpty()) {
        // First scan finished: restore the saved (or command-line) vehicle if it is installed.
        const QString pending = std::exchange(m_pendingVehicleId, QString());
        if (m_addons.vehicle(pending)) {
            selectVehicle(pending, {});
            emit addonsChanged();
            return;
        }
    }
    const auto *selected = m_addons.vehicle(m_vehicleId);
    if (m_vehicleId != QLatin1String("sedan") && !selected) {
        selectVehicle(QStringLiteral("sedan"),
            QStringLiteral("The selected add-on is unavailable. Returned to the original sedan."));
    } else if (selected && selected->revision != m_vehicleRevision) {
        // The package was updated in place: its model, options or lessons may differ.
        selectVehicle(m_vehicleId, QStringLiteral("Vehicle add-on updated. Simulation reset and paused."));
    }
    emit addonsChanged();
}

bool AppController::removeAddon(const QString &id)
{
    // The registry emits changed after it removes the catalog entry. addonsUpdated then
    // selects the sedan if needed, so a refused removal keeps the simulation intact.
    const QString error = m_addons.uninstall(id);
    setMessage(error.isEmpty() ? QStringLiteral("Add-on removed. The built-in vehicle remains available.") : error);
    return error.isEmpty();
}

QString AppController::vehicleName() const
{
    if (const auto *vehicle = m_addons.vehicle(m_vehicleId))
        return vehicle->name;
    return QStringLiteral("Original sedan");
}

void AppController::setVehicleId(const QString &id)
{
    if (id != QLatin1String("sedan") && !m_addons.vehicle(id)) {
        if (m_addons.initialScanPending() && AddonRegistry::validId(id))
            m_pendingVehicleId = id; // selected when the first scan finds it
        return;
    }
    m_pendingVehicleId.clear();
    if (id == m_vehicleId)
        return;
    QSettings().setValue(QLatin1String(kVehicleKey), id);
    selectVehicle(id, QString());
    setMessage(vehicleName() + QStringLiteral(" selected — fresh simulation, paused"));
}

bool AppController::setStartupVehicle(const QString &id)
{
    setVehicleId(id);
    if (m_vehicleId == id)
        return true;
    useSedanAtStartup();
    return false;
}

void AppController::useSedanAtStartup()
{
    m_pendingVehicleId.clear();
    if (m_vehicleId != QLatin1String("sedan"))
        selectVehicle(QStringLiteral("sedan"), {});
}

void AppController::selectVehicle(const QString &id, const QString &message)
{
    m_vehicleId = id;
    const auto *vehicle = m_addons.vehicle(id);
    m_vehicleRevision = vehicle ? vehicle->revision : QString();
    m_userConfig = configurationFor(id);
    checkBuiltinLessons();
    ++m_modelRevision;
    setRunning(false);
    rebuild(m_userConfig);
    emit vehicleChanged();
    emit scenariosChanged(); // now for the new simulation
    emit equipmentChanged();
    if (!message.isEmpty())
        setMessage(message);
}

QVariantList AppController::scenarios() const
{
    // Built-in lessons for this vehicle's simulation, then the add-on vehicle's own lessons.
    QVariantList list;
    const QString kind = simulation();
    for (const auto &v : m_builtinLessons)
        if (v.toMap().value(QStringLiteral("simulations")).toStringList().contains(kind)
            && (!m_lessonFilter || m_profileLessons.contains(v.toMap().value(QStringLiteral("path")).toString())))
            list.append(v);
    if (const auto *vehicle = m_addons.vehicle(m_vehicleId)) {
        for (const AddonLesson &lesson : vehicle->lessons) {
            QJsonArray equipment;
            for (const QString &id : lesson.equipment)
                equipment.append(id);
            list.append(QVariantMap{{QStringLiteral("path"), lesson.path},
                {QStringLiteral("simulations"), lesson.simulations}, {QStringLiteral("name"), lesson.name},
                {QStringLiteral("description"), lesson.description}, {QStringLiteral("lesson"), lesson.guide},
                {QStringLiteral("level"), lesson.level}, {QStringLiteral("topics"), lesson.topics},
                {QStringLiteral("equipment"), equipmentNames(equipment)}, {QStringLiteral("steps"), lesson.steps},
                {QStringLiteral("addon"), vehicle->addonId}});
        }
    }
    return list;
}

QString AppController::modelAssetPath() const
{
    const auto *vehicle = m_addons.vehicle(m_vehicleId);
    return vehicle ? vehicle->modelPath : QString();
}

QString AppController::modelAssetName() const
{
    const QFileInfo f(modelAssetPath());
    return f.isFile() ? f.fileName() : QString();
}

qint64 AppController::modelAssetSize() const
{
    const QFileInfo f(modelAssetPath());
    return f.isFile() && f.size() <= addonlimits::kMaxFileBytes ? f.size() : 0;
}

void AppController::setManualGear(int gear)
{
    if (!manualTransmission())
        return;
    gear = std::clamp(gear, reverseGear() ? -1 : 0, m_sim->vehicle().params().gearCount);
    auto &d = m_sim->driver();
    if (gear == d.manualGear)
        return;
    if (d.clutch < DriverInputs::kClutchDisengaged) {
        setMessage(QStringLiteral("Pull the clutch fully before changing gear."));
        return;
    }
    if (!shiftReachable(m_sim->vehicle().params(), d.manualGear, gear)) {
        setMessage(QStringLiteral("Sequential gearbox: one gear per lever stroke, in the order 1-N-2-3-4-5-6."));
        return;
    }
    if ((gear < 0 || d.manualGear < 0) && m_sim->vehicle().speedKph() > 1) {
        setMessage(QStringLiteral("Stop before selecting or leaving reverse."));
        return;
    }
    d.manualGear = gear;
    d.selector = gear < 0 ? Selector::R : gear > 0 ? Selector::D : Selector::N;
    emit inputsChanged();
}

bool AppController::gearReachable(int from, int to) const
{
    return manualTransmission() && to >= (reverseGear() ? -1 : 0) && to <= m_sim->vehicle().params().gearCount
        && shiftReachable(m_sim->vehicle().params(), from, to);
}

void AppController::setClutch(double percent)
{
    m_sim->driver().clutch = std::clamp(percent, 0.0, 100.0) / 100.0;
    emit inputsChanged();
}

void AppController::setRearBrake(double percent)
{
    m_sim->driver().rearBrake = std::clamp(percent, 0.0, 100.0) / 100.0;
    emit inputsChanged();
}

void AppController::setSideStand(bool down)
{
    m_sim->driver().sideStand = down;
    emit inputsChanged();
}

void AppController::setEngineStop(bool stop)
{
    m_sim->driver().engineStop = stop;
    emit inputsChanged();
}

void AppController::setTippedOver(bool tipped)
{
    m_sim->driver().tippedOver = tipped;
    emit inputsChanged();
}
