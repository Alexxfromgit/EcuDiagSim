#pragma once

#include "vehicle/VehicleConfig.h"

#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QHash>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVersionNumber>

#include <atomic>
#include <memory>

namespace ecusim {

/// Metadata of one packaged lesson, read once while the package is validated.
struct AddonLesson
{
    QString path;          ///< absolute path of the lesson file
    QString name, description, guide, level;
    QStringList topics, equipment, simulations;
    int steps = 0;
};

struct AddonVehicle
{
    QString id, name, description, addonId, modelPath, revision;
    VehicleKind simulation = VehicleKind::AutomaticCar;
    QStringList equipmentOptions, defaultEquipment;
    QList<AddonLesson> lessons;
    std::shared_ptr<const VehicleProfile> profile;
};

struct InstalledAddon
{
    QString id, name, version, publisher, description, license, licenseFile, directory, error, revision;
    QList<AddonVehicle> vehicles;
    bool valid() const { return error.isEmpty(); }
};

/// SHA-256 of a file, remembered with the size and modification time it was computed for.
struct FileDigest
{
    qint64 size = -1;
    qint64 modifiedMs = 0;
    QString sha256;
};
using DigestCache = QHash<QString, FileDigest>;

/// Package format limits (schemas 1 and 2). scripts/package-addon.py enforces the same values and
/// tests/addon-conformance holds the cases both implementations must agree on.
namespace addonlimits {
constexpr qint64 kMaxFileBytes = 150 * 1024 * 1024;
constexpr qint64 kMaxPackageBytes = 512 * 1024 * 1024;
constexpr qint64 kMaxJsonBytes = 1024 * 1024;
constexpr int kMaxFiles = 256;
constexpr int kMaxVehicles = 32;
constexpr int kMaxLessons = 128;
constexpr int kMaxTextLength = 200;
constexpr int kMaxDescriptionLength = 2000;
} // namespace addonlimits

/// Discovers data-only packages installed separately from the application. No package code is
/// loaded or executed. A package is available only after its complete manifest and files pass
/// validation. Installers publish a finished directory by rename, never by incremental copying.
///
/// Validation hashes every file, so it runs on a worker thread: the registry starts empty and
/// emits changed() when the first scan completes. Digests are cached by path, size and
/// modification time, so later rescans only hash files that changed. Changes are found by
/// watching the root folder (installs, updates and removals rename entries in it) and by a
/// two-second metadata poll (names, sizes, times; no hashing) for anything else.
class AddonRegistry : public QObject
{
    Q_OBJECT
public:
    explicit AddonRegistry(QString directory, QString appVersion, QObject *parent = nullptr);
    ~AddonRegistry() override;

    /// ECUSIM_ADDONS_DIR when it is an absolute path, else the per-user data location.
    static QString defaultDirectory();
    static bool validId(const QString &id);

    QString directory() const { return m_directory; }
    const QList<InstalledAddon> &addons() const { return m_addons; }
    const AddonVehicle *vehicle(const QString &id) const;
    int installedCount() const;
    /// True until the first scan has completed.
    bool initialScanPending() const { return !m_scanned; }
    bool scanning() const { return m_scanInFlight; }

    /// Requests a scan in the background; requests during a running scan are coalesced.
    void rescan();
    /// Runs any requested scan to completion, processing events. For tests and start-up
    /// options that need the catalog. Returns false on timeout.
    bool waitForScan(int timeoutMs = 60000);
    /// Removes a discovered package only within this registry's root. Returns a user-facing error.
    QString uninstall(const QString &id);

    /// Validates one package directory. Thread-safe; uses and updates the digest cache.
    static InstalledAddon readAddon(const QString &directory, const QVersionNumber &appVersion,
        DigestCache *cache, const std::atomic_bool *cancel = nullptr);

signals:
    /// The set of add-ons, their validity or their contents changed (and after the first scan).
    void changed();

private:
    struct ScanResult
    {
        QList<InstalledAddon> addons;
        DigestCache cache;
        QString inventory;
        bool cancelled = false;
    };
    static ScanResult scan(QString directory, QVersionNumber appVersion, DigestCache cache,
        std::shared_ptr<std::atomic_bool> cancel);
    static QString inventory(const QString &directory);
    static QString fingerprint(const QList<InstalledAddon> &addons);
    void startScan();
    void scanFinished();
    void watch();

    QString m_directory;
    QVersionNumber m_appVersion;
    QList<InstalledAddon> m_addons;
    DigestCache m_cache;
    QString m_inventory;
    bool m_scanned = false;
    bool m_scanInFlight = false;
    bool m_rescanRequested = false;
    std::shared_ptr<std::atomic_bool> m_cancel = std::make_shared<std::atomic_bool>(false);
    QFutureWatcher<ScanResult> m_future;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
    QTimer m_poll;
};

} // namespace ecusim
