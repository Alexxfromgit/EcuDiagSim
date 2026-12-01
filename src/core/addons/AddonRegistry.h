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
#include <optional>

namespace ecusim {

/// Metadata of one packaged lesson, read once while the package is validated.
struct AddonLesson
{
    QString path;          ///< absolute path of the lesson file
    QString sha256;
    QString name, description, guide, level;
    QStringList topics, equipment, simulations;
    int steps = 0;
};

struct AddonVehicle
{
    QString id, name, description, addonId, modelPath, revision;
    QString modelSha256; ///< the model's digest from the verified inventory (see readVerified)
    VehicleKind simulation = VehicleKind::AutomaticCar;
    QStringList equipmentOptions, defaultEquipment;
    QList<AddonLesson> lessons;
    std::shared_ptr<const VehicleProfile> profile;
};

struct InstalledAddon
{
    QString id, name, version, publisher, description, license, licenseFile, directory, error, revision;
    QString licenseSha256;
    QList<AddonVehicle> vehicles;
    bool valid() const { return error.isEmpty(); }
};

/// SHA-256 of a file, remembered with the file metadata and the package manifest it was
/// computed for. Any difference in size, modification, metadata change or creation time, or a
/// new manifest (every installer update writes one), makes the file hashed again.
struct FileDigest
{
    qint64 size = -1;
    qint64 modifiedMs = 0;
    qint64 changedMs = 0; ///< metadata change time (POSIX ctime: not settable by a program)
    qint64 bornMs = 0;    ///< creation time, where the file system records it
    QString revision;     ///< SHA-256 of the manifest that declared the file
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
/// emits changed() when the first scan completes. Digests are cached by path, file metadata and
/// manifest (FileDigest), so later rescans only hash files that changed. Content handed to
/// another component at use time (such as a vehicle model or license) is read once more and
/// checked against its inventory digest (readVerified). Changes are found by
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
    /// options that need the catalog. Never blocks longer than the timeout, even while the
    /// worker thread is stuck in file I/O; returns false on timeout (the scan keeps running and
    /// its result is applied when it finishes).
    bool waitForScan(int timeoutMs = 60000);
    /// Removes a discovered package only within this registry's root, holding the installers'
    /// per-package lock (see InstallerLock in the .cpp), so an installer running at the same time
    /// cannot publish the package again. Returns a user-facing error.
    QString uninstall(const QString &id);
    /// Windows: the named mutexes of the install/remove handshake (see InstallerLock in the .cpp).
    /// Setup holds the install mutex from its first step; the app holds the remove mutex while
    /// it deletes the package. Each creates its own first and then looks for the other's.
    static QString installMutexName(const QString &id) { return QStringLiteral("EcuDiagSimAddonInstall-") + id; }
    static QString removeMutexName(const QString &id) { return QStringLiteral("EcuDiagSimAddonRemove-") + id; }

    /// The bytes of a package file, or nothing unless they are at most maxBytes long and their
    /// SHA-256 equals the digest recorded by validation. Reads and checks the same bytes it
    /// returns, so a file replaced (or relinked) after validation is refused.
    static std::optional<QByteArray> readVerified(const QString &path, const QString &sha256,
        qint64 maxBytes = addonlimits::kMaxFileBytes);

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
