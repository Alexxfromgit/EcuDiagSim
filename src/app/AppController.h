#pragma once

#include "ScannerViewModel.h"
#include "TraceModel.h"
#include "UpdateService.h"
#include "addons/AddonRegistry.h"
#include "sim/Simulation.h"

#include <QElapsedTimer>
#include <QHash>
#include <QSet>
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <memory>
#include <optional>

/// The application's single QML entry point ("App"): owns the simulation, drives it in
/// real time and exposes driver inputs, cluster state, faults, scenarios and the
/// trace/scanner view models.
class AppController : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(App)
    QML_SINGLETON

    // --- simulation control ---
    Q_PROPERTY(bool running READ running WRITE setRunning NOTIFY runningChanged)
    Q_PROPERTY(double speedFactor READ speedFactor WRITE setSpeedFactor NOTIFY speedFactorChanged)
    Q_PROPERTY(double simTime READ simTime NOTIFY frameUpdated)
    Q_PROPERTY(double busLoad READ busLoad NOTIFY slowUpdated)
    Q_PROPERTY(double frameRate READ frameRate NOTIFY slowUpdated)
    Q_PROPERTY(QString errorText READ errorText CONSTANT)
    Q_PROPERTY(QVariantMap electrical READ electrical NOTIFY frameUpdated)
    Q_PROPERTY(QVariantList electricalNodes READ electricalNodes NOTIFY vehicleChanged)
    // Small per-frame view of the circuit, for panels that do not need every branch.
    Q_PROPERTY(bool electricalFitted READ electricalFitted NOTIFY frameUpdated)
    Q_PROPERTY(QVariantMap electricalBattery READ electricalBattery NOTIFY frameUpdated)

    // --- settings (saved between runs) ---
    Q_PROPERTY(bool startOnLaunch READ startOnLaunch WRITE setStartOnLaunch NOTIFY settingsChanged)
    Q_PROPERTY(double defaultSpeed READ defaultSpeed WRITE setDefaultSpeed NOTIFY settingsChanged)
    Q_PROPERTY(bool reducedMotion READ reducedMotion WRITE setReducedMotion NOTIFY settingsChanged)

    // --- vehicle equipment ---
    /// Lists, per item, the lessons that use it: follows the lesson list (scenariosChanged is also
    /// emitted for every vehicle change).
    Q_PROPERTY(QVariantList equipmentCatalog READ equipmentCatalog NOTIFY scenariosChanged)
    Q_PROPERTY(QVariantList vehicleCatalog READ vehicleCatalog NOTIFY addonsChanged)
    /// The selected vehicle: "sedan" (built in) or an installed add-on vehicle's ID.
    Q_PROPERTY(QString vehicleId READ vehicleId WRITE setVehicleId NOTIFY vehicleChanged)
    Q_PROPERTY(QString vehicleName READ vehicleName NOTIFY vehicleChanged)
    /// Its built-in simulation: "automatic-car", "manual-car" or "motorcycle".
    Q_PROPERTY(QString simulation READ simulation NOTIFY vehicleChanged)
    Q_PROPERTY(bool manualTransmission READ manualTransmission NOTIFY vehicleChanged)
    Q_PROPERTY(bool motorcycle READ motorcycle NOTIFY vehicleChanged)
    Q_PROPERTY(bool reverseGear READ reverseGear NOTIFY vehicleChanged)
    Q_PROPERTY(double steeringLock READ steeringLock NOTIFY vehicleChanged)
    Q_PROPERTY(double redlineRpm READ redlineRpm NOTIFY vehicleChanged)
    Q_PROPERTY(QVariantList installedAddons READ installedAddons NOTIFY addonsChanged)
    Q_PROPERTY(int installedAddonCount READ installedAddonCount NOTIFY addonsChanged)
    Q_PROPERTY(QString addonsDirectory READ addonsDirectory CONSTANT)
    Q_PROPERTY(QString modelAssetName READ modelAssetName NOTIFY vehicleChanged)
    Q_PROPERTY(qint64 modelAssetSize READ modelAssetSize NOTIFY vehicleChanged)
    Q_PROPERTY(int gearCount READ gearCount NOTIFY vehicleChanged)
    /// Changes whenever the selected vehicle's model file may have changed (vehicle or package update).
    Q_PROPERTY(int modelRevision READ modelRevision NOTIFY vehicleChanged)
    /// What the user has chosen in Settings.
    Q_PROPERTY(QStringList equipment READ equipment NOTIFY equipmentChanged)
    /// What the current vehicle has: the user's choice plus what a running lesson needs.
    Q_PROPERTY(QStringList fitted READ fitted NOTIFY equipmentChanged)

    // --- driver inputs ---
    Q_PROPERTY(int ignition READ ignition WRITE setIgnition NOTIFY inputsChanged)
    Q_PROPERTY(double throttle READ throttle WRITE setThrottle NOTIFY inputsChanged)
    Q_PROPERTY(double brake READ brake WRITE setBrake NOTIFY inputsChanged)
    Q_PROPERTY(int selector READ selector WRITE setSelector NOTIFY inputsChanged)
    Q_PROPERTY(int headlamps READ headlamps WRITE setHeadlamps NOTIFY inputsChanged)
    Q_PROPERTY(bool highBeam READ highBeam WRITE setHighBeam NOTIFY inputsChanged)
    Q_PROPERTY(bool turnLeft READ turnLeft WRITE setTurnLeft NOTIFY inputsChanged)
    Q_PROPERTY(bool turnRight READ turnRight WRITE setTurnRight NOTIFY inputsChanged)
    Q_PROPERTY(bool hazard READ hazard WRITE setHazard NOTIFY inputsChanged)
    Q_PROPERTY(bool doorLock READ doorLock WRITE setDoorLock NOTIFY inputsChanged)
    Q_PROPERTY(QVariantList doors READ doors NOTIFY inputsChanged)
    Q_PROPERTY(bool parkBrake READ parkBrake WRITE setParkBrake NOTIFY inputsChanged)
    Q_PROPERTY(bool seatBelt READ seatBelt WRITE setSeatBelt NOTIFY inputsChanged)
    Q_PROPERTY(double steering READ steering WRITE setSteering NOTIFY inputsChanged)
    Q_PROPERTY(int surface READ surface WRITE setSurface NOTIFY inputsChanged)
    Q_PROPERTY(int manualGear READ manualGear WRITE setManualGear NOTIFY inputsChanged)
    Q_PROPERTY(double clutch READ clutch WRITE setClutch NOTIFY inputsChanged)
    Q_PROPERTY(double rearBrake READ rearBrake WRITE setRearBrake NOTIFY inputsChanged)
    Q_PROPERTY(bool sideStand READ sideStand WRITE setSideStand NOTIFY inputsChanged)
    Q_PROPERTY(bool engineStop READ engineStop WRITE setEngineStop NOTIFY inputsChanged)
    Q_PROPERTY(bool tippedOver READ tippedOver WRITE setTippedOver NOTIFY inputsChanged)

    // --- vehicle state for the views ---
    Q_PROPERTY(QVariantMap cluster READ cluster NOTIFY frameUpdated)
    Q_PROPERTY(QVariantMap vehicle READ vehicle NOTIFY frameUpdated)
    /// The vehicle's profile document; large, so kept out of the per-frame vehicle map.
    Q_PROPERTY(QVariantMap vehicleProfile READ vehicleProfile NOTIFY vehicleChanged)
    /// The same document as compact JSON for the 3D view, which receives it only when the vehicle
    /// changes (empty without a profile).
    Q_PROPERTY(QString vehicleProfileJson READ vehicleProfileJson NOTIFY vehicleChanged)
    Q_PROPERTY(QVariantList ecus READ ecus NOTIFY slowUpdated)
    Q_PROPERTY(QVariantList sensors READ sensors NOTIFY slowUpdated)
    /// Ids of the fitted sensors; changes only with the equipment, so views can use it as a stable model.
    Q_PROPERTY(QStringList sensorIds READ sensorIds NOTIFY equipmentChanged)

    // --- faults ---
    Q_PROPERTY(QVariantList faultTargets READ faultTargets NOTIFY equipmentChanged)
    Q_PROPERTY(QVariantList activeFaults READ activeFaults NOTIFY faultsChanged)

    // --- scenarios and replay ---
    /// Built-in lessons for this simulation, then the add-on vehicle's own. For a profile that
    /// changes the physics, only the built-in lessons that pass on it (checked in the background).
    Q_PROPERTY(QVariantList scenarios READ scenarios NOTIFY scenariosChanged)
    /// True while the built-in lessons are being checked against the vehicle's profile.
    Q_PROPERTY(bool lessonCheckPending READ lessonCheckPending NOTIFY scenariosChanged)
    Q_PROPERTY(QVariantList scenarioLog READ scenarioLog NOTIFY scenarioChanged)
    Q_PROPERTY(QString scenarioState READ scenarioState NOTIFY scenarioChanged)
    Q_PROPERTY(QString scenarioName READ scenarioName NOTIFY scenarioChanged)
    Q_PROPERTY(double scenarioProgress READ scenarioProgress NOTIFY slowUpdated)
    Q_PROPERTY(bool replaying READ replaying NOTIFY slowUpdated)
    Q_PROPERTY(double replayProgress READ replayProgress NOTIFY slowUpdated)
    Q_PROPERTY(QString message READ message NOTIFY messageChanged)

    Q_PROPERTY(TraceModel *trace READ trace CONSTANT)
    Q_PROPERTY(ScannerViewModel *scanner READ scanner CONSTANT)
    Q_PROPERTY(UpdateService *updates READ updates CONSTANT)

public:
    QVariantMap electrical() const;
    QVariantList electricalNodes() const { return electrical().value(QStringLiteral("nodes")).toList(); }
    bool electricalFitted() const;
    QVariantMap electricalBattery() const;
    /// One circuit branch as in electrical().branches, or undefined for an unknown ID. Typed QVariant
    /// on purpose: Qt 6.8's QML compiler crashes reading a property of a returned QVariantMap.
    Q_INVOKABLE QVariant electricalBranch(const QString &id) const;
    Q_INVOKABLE QVariantMap measureVoltage(const QString &positive, const QString &negative) const;
    explicit AppController(QObject *parent = nullptr);
    ~AppController() override;

    ecusim::Simulation &sim() { return *m_sim; }

    bool running() const { return m_running; }
    void setRunning(bool running);
    double speedFactor() const { return m_speed; }
    void setSpeedFactor(double factor);
    double simTime() const { return static_cast<double>(m_sim->nowMs()) / 1000.0; }
    double busLoad() const { return m_sim->bus().busLoad(); }
    double frameRate() const { return m_frameRate; }
    QString errorText() const { return m_sim->errorString(); }

    static constexpr const char *kStartOnLaunchKey = "simulation/startOnLaunch";
    static constexpr const char *kDefaultSpeedKey = "simulation/defaultSpeed";
    static constexpr const char *kReducedMotionKey = "display/reducedMotion";
    static constexpr const char *kEquipmentKey = "vehicle/equipment";
    static constexpr const char *kVehicleKey = "vehicle/selected"; ///< the chosen vehicle ID

    bool startOnLaunch() const;
    void setStartOnLaunch(bool on);
    double defaultSpeed() const;
    void setDefaultSpeed(double factor);
    bool reducedMotion() const;
    void setReducedMotion(bool on);

    QVariantList equipmentCatalog() const;
    QStringList equipment() const { return m_userConfig.ids(); }
    QStringList fitted() const { return m_sim->config().ids(); }
    /// Saves the choice and builds a new vehicle with it.
    Q_INVOKABLE void setEquipment(const QStringList &ids);
    QVariantList vehicleCatalog() const;
    QString vehicleId() const { return m_vehicleId; }
    /// Selects a vehicle and starts a fresh, paused simulation. An add-on vehicle requested
    /// before the first add-on scan has finished is selected as soon as it is found.
    void setVehicleId(const QString &id);
    QString vehicleName() const;
    QString simulation() const { return m_userConfig.kindId(); }
    bool manualTransmission() const { return m_userConfig.manual(); }
    bool motorcycle() const { return m_userConfig.motorcycle(); }
    int gearCount() const { return m_userConfig.parameters().gearCount; }
    bool reverseGear() const { return m_sim->vehicle().params().reverseRatio > 0.0; }
    double steeringLock() const { return m_sim->vehicle().params().steeringLockDeg; }
    double redlineRpm() const { return m_sim->vehicle().redlineRpm(); }
    QVariantList installedAddons() const;
    int installedAddonCount() const { return static_cast<int>(m_addons.addons().size()); }
    QString addonsDirectory() const { return m_addons.directory(); }
    Q_INVOKABLE void refreshAddons() { m_addons.rescan(); }
    Q_INVOKABLE bool removeAddon(const QString &id);
    Q_INVOKABLE QString addonLicenseText(const QString &id) const;
    /// Waits for pending add-on scans (tests, command-line start-up). False on timeout.
    bool waitForAddons(int timeoutMs = 60000) { return m_addons.waitForScan(timeoutMs); }
    QString modelAssetName() const;
    qint64 modelAssetSize() const;
    int modelRevision() const { return m_modelRevision; }
    /// For the viewer's model URL handler: only the selected vehicle's model may be read.
    /// The selected add-on vehicle's model file and its verified digest; nothing for another ID.
    struct ModelAsset
    {
        QString path, sha256;
    };
    std::optional<ModelAsset> modelAsset(const QString &vehicleId) const
    {
        const auto *vehicle = vehicleId == m_vehicleId ? m_addons.vehicle(vehicleId) : nullptr;
        return vehicle ? std::optional<ModelAsset>(ModelAsset{vehicle->modelPath, vehicle->modelSha256}) : std::nullopt;
    }
    /// Apply an explicit command-line vehicle choice or fall back to the sedan for this launch.
    bool setStartupVehicle(const QString &id);
    void useSedanAtStartup();

    int manualGear() const { return m_sim->driver().manualGear; }
    void setManualGear(int gear);
    /// True when the gearbox can shift from one gear to the other in one go (sequential
    /// motorcycle gearbox: adjacent positions only). The clutch and standstill rules still apply.
    Q_INVOKABLE bool gearReachable(int from, int to) const;
    double clutch() const { return m_sim->driver().clutch * 100; }
    void setClutch(double percent);
    double rearBrake() const { return m_sim->driver().rearBrake * 100; }
    void setRearBrake(double percent);
    bool sideStand() const { return m_sim->driver().sideStand; }
    void setSideStand(bool down);
    bool engineStop() const { return m_sim->driver().engineStop; }
    void setEngineStop(bool stop);
    bool tippedOver() const { return m_sim->driver().tippedOver; }
    void setTippedOver(bool tipped);

    int ignition() const { return m_sim->driver().ignition == ecusim::Ignition::Off ? 0 : 1; }
    void setIgnition(int on);
    double throttle() const { return m_sim->driver().throttlePedal * 100.0; }
    void setThrottle(double percent);
    double brake() const { return m_sim->driver().brakePedal * 100.0; }
    void setBrake(double percent);
    int selector() const { return static_cast<int>(m_sim->driver().selector); }
    void setSelector(int position);
    int headlamps() const { return m_sim->driver().headlamps; }
    void setHeadlamps(int mode);
    bool highBeam() const { return m_sim->driver().highBeam; }
    void setHighBeam(bool on);
    bool turnLeft() const { return m_sim->driver().turnLeft; }
    void setTurnLeft(bool on);
    bool turnRight() const { return m_sim->driver().turnRight; }
    void setTurnRight(bool on);
    bool hazard() const { return m_sim->driver().hazard; }
    void setHazard(bool on);
    bool doorLock() const { return m_sim->driver().doorLock; }
    void setDoorLock(bool on);
    QVariantList doors() const;
    bool parkBrake() const { return m_sim->driver().parkBrake; }
    void setParkBrake(bool on);
    bool seatBelt() const { return m_sim->driver().seatBelt; }
    void setSeatBelt(bool on);
    double steering() const { return m_sim->driver().steering; }
    void setSteering(double degrees);
    int surface() const { return m_sim->driver().surface; }
    void setSurface(int surface);

    QVariantMap cluster() const;
    QVariantMap vehicle() const;
    QVariantMap vehicleProfile() const;
    QString vehicleProfileJson() const;
    QVariantList ecus() const;
    QVariantList sensors() const;
    QStringList sensorIds() const;
    QVariantList faultTargets() const;
    QVariantList activeFaults() const;

    QVariantList scenarios() const;
    bool lessonCheckPending() const { return m_lessonCheckPending; }
    /// Waits for the background lesson check (tests). False on timeout.
    bool waitForLessonCheck(int timeoutMs = 300000);
    /// The --scenario start-up option: a lesson file, or the number (1..n) of a listed lesson,
    /// resolved once the lesson list is final. False, with a message, when nothing started.
    bool runStartupScenario(const QString &value, int timeoutMs = 300000);
    QVariantList scenarioLog() const { return m_scenarioLog; }
    QString scenarioState() const;
    QString scenarioName() const;
    double scenarioProgress() const;
    bool replaying() const { return m_sim->replaying(); }
    double replayProgress() const { return m_sim->replayProgress(); }
    QString message() const { return m_message; }

    TraceModel *trace() { return m_trace; }
    ScannerViewModel *scanner() { return m_scanner; }
    UpdateService *updates() { return m_updates; }

    Q_INVOKABLE void step(int milliseconds);
    Q_INVOKABLE void reset();
    Q_INVOKABLE void startEngine();
    Q_INVOKABLE void setDoor(int index, bool ajar);
    /// Fills the tank (litres < 0: to the brim).
    Q_INVOKABLE void refuel(double litres = -1.0);
    Q_INVOKABLE void resetTrip();
    /// Frontal crash at the current speed; the airbag module decides whether to deploy.
    Q_INVOKABLE void crash();
    Q_INVOKABLE void replaceAirbags();

    Q_INVOKABLE bool injectFault(const QString &targetId, const QString &faultType, const QString &p1,
        const QString &p2);
    Q_INVOKABLE void clearFault(const QString &targetId);
    Q_INVOKABLE void clearAllFaults();
    Q_INVOKABLE QString faultHint(const QString &targetId, const QString &faultType) const;

    Q_INVOKABLE void runScenario(const QString &path);
    Q_INVOKABLE void runScenarioFile(const QUrl &file);
    Q_INVOKABLE void stopScenario();

    Q_INVOKABLE void saveTrace(const QUrl &file);
    Q_INVOKABLE void loadReplay(const QUrl &file);
    Q_INVOKABLE void stopReplay();

signals:
    void addonsChanged();
    void runningChanged();
    void settingsChanged();
    void equipmentChanged();
    void vehicleChanged();
    void speedFactorChanged();
    void frameUpdated(); ///< after every batch of simulation steps (display rate)
    void slowUpdated();  ///< a few times per second
    void inputsChanged();
    void faultsChanged();
    void scenarioChanged();
    void scenariosChanged();
    void messageChanged();

private:
    void addonsUpdated();
    void checkBuiltinLessons();
    bool isBuiltinLesson(const QString &path) const;
    ecusim::VehicleConfig configurationFor(const QString &id) const;
    QStringList availableEquipment() const;
    void createSimulation(const ecusim::VehicleConfig &config);
    void rebuild(const ecusim::VehicleConfig &config);
    void onTimer();
    void advance(int steps);
    void setMessage(const QString &text);
    QString modelAssetPath() const;
    QString equipmentSettingsKey() const;

    std::unique_ptr<ecusim::Simulation> m_sim;
    ecusim::AddonRegistry m_addons;
    void selectVehicle(const QString &id, const QString &message);
    QString m_vehicleId = QStringLiteral("sedan");
    QString m_vehicleRevision;
    QString m_pendingVehicleId; ///< requested before the first add-on scan finished
    int m_modelRevision = 0;
    QVariantList m_builtinLessons;
    // Built-in lessons are written for the generic vehicles. With a profile that changes their
    // parameters, only those that pass on m_userConfig are offered.
    bool m_lessonFilter = false;
    bool m_lessonCheckPending = false;
    QSet<QString> m_profileLessons;
    std::shared_ptr<std::atomic_bool> m_lessonCheckCancel; ///< of the check in progress
    // faultTargets() is read from QML far more often than it changes (equipmentChanged): built once.
    mutable QVariantList m_faultTargets;
    mutable bool m_faultTargetsValid = false;
    mutable QVariantMap m_vehicleProfile;
    mutable bool m_vehicleProfileValid = false;
    mutable QString m_vehicleProfileJson;
    mutable bool m_vehicleProfileJsonValid = false;
    QHash<QString, quint64> m_vehicleFrameCounts;
    TraceModel *m_trace;
    ScannerViewModel *m_scanner;
    UpdateService *m_updates;
    QTimer m_timer;
    QElapsedTimer m_clock;
    double m_debtMs = 0.0;
    ecusim::VehicleConfig m_userConfig;
    bool m_running = false;
    double m_speed = 1.0;
    int m_slowCounter = 0;
    quint64 m_lastFrameCount = 0;
    qint64 m_lastRateSimMs = 0;
    double m_frameRate = 0.0;
    QString m_lastFaults;
    ecusim::DriverInputs m_lastInputs;

    QVariantList m_scenarioLog;
    QString m_message;
};
