#include "addons/AddonRegistry.h"
#include "vehicle/VehicleProfile.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QVersionNumber>
#include <QEventLoop>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>
#include <QtEndian>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ecusim {
namespace {
using namespace addonlimits;

/// Directory entries naming this file: more than one is a hard link to content that may also
/// live outside the package. -1 when it cannot be read.
qint64 linkCount(const QString &path)
{
#ifdef Q_OS_WIN
    const HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()), 0,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return -1;
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileInformationByHandle(file, &info);
    CloseHandle(file);
    return ok ? static_cast<qint64>(info.nNumberOfLinks) : -1;
#else
    struct stat st{};
    if (::lstat(QFile::encodeName(path).constData(), &st) != 0)
        return -1;
    return static_cast<qint64>(st.st_nlink);
#endif
}

/// Keeps the app's removal of a package and an installer for it from interleaving (the installer
/// could otherwise publish the package again, or restore a backup, during the removal).
/// - macOS, Linux: the POSIX installer's own lock, the folder <root>/.lock-<id> holding the owner's
///   process ID; a lock whose process is gone is stale.
/// - Windows: a handshake of two named mutexes (scripts/package-addon.py, InitializeSetup). Setup
///   creates the install mutex before it touches anything, then gives up if the remove mutex
///   exists; the app creates the remove mutex, then gives up if the install mutex exists. Each
///   sets its own flag before checking the other's, so at least one of them always backs off.
class InstallerLock
{
public:
    InstallerLock(const QString &root, const QString &id)
    {
#ifdef Q_OS_WIN
        Q_UNUSED(root);
        const QString remove = AddonRegistry::removeMutexName(id);
        m_mutex = CreateMutexW(nullptr, FALSE, reinterpret_cast<LPCWSTR>(remove.utf16()));
        if (!m_mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
            release(); // another removal of this package is in progress
            return;
        }
        const QString install = AddonRegistry::installMutexName(id);
        if (const HANDLE setup = OpenMutexW(SYNCHRONIZE, FALSE, reinterpret_cast<LPCWSTR>(install.utf16()))) {
            CloseHandle(setup); // Setup for this add-on is running
            release();
            return;
        }
        m_acquired = true;
#else
        m_path = QDir(root).filePath(QStringLiteral(".lock-") + id);
        if (QFileInfo(m_path).isSymLink())
            return;
        if (!QDir().mkdir(m_path)) {
            QFile owner(QDir(m_path).filePath(QStringLiteral("pid")));
            const QByteArray text = owner.open(QIODevice::ReadOnly) ? owner.readAll().trimmed() : QByteArray();
            bool numeric = false;
            const qint64 pid = text.toLongLong(&numeric);
            // No process ID yet: an installer is between creating the lock and writing it.
            if (!numeric || pid <= 0 || ::kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM)
                return;
            if (!QDir(m_path).removeRecursively() || !QDir().mkdir(m_path))
                return; // a stale lock that cannot be replaced, or another process was faster
        }
        QFile pidFile(QDir(m_path).filePath(QStringLiteral("pid")));
        if (!pidFile.open(QIODevice::WriteOnly) || pidFile.write(QByteArray::number(::getpid()) + '\n') <= 0) {
            pidFile.close();
            QDir(m_path).removeRecursively();
            return;
        }
        m_acquired = true;
#endif
    }
    ~InstallerLock()
    {
#ifdef Q_OS_WIN
        release();
#else
        if (m_acquired)
            QDir(m_path).removeRecursively();
#endif
    }
    InstallerLock(const InstallerLock &) = delete;
    InstallerLock &operator=(const InstallerLock &) = delete;
    bool acquired() const { return m_acquired; }

private:
    bool m_acquired = false;
#ifdef Q_OS_WIN
    void release()
    {
        if (m_mutex)
            CloseHandle(m_mutex); // the named mutex disappears with its last handle
        m_mutex = nullptr;
    }
    HANDLE m_mutex = nullptr;
#else
    QString m_path;
#endif
};

bool cancelled(const std::atomic_bool *cancel) { return cancel && cancel->load(); }

bool safeRelativePath(const QString &path)
{
    static const QRegularExpression pattern(QRegularExpression::anchoredPattern(QStringLiteral("[A-Za-z0-9][A-Za-z0-9._-]*(/[A-Za-z0-9][A-Za-z0-9._-]*)*")));
    static const QRegularExpression reserved(QRegularExpression::anchoredPattern(QStringLiteral("(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])")));
    if (path.size() > kMaxTextLength || !pattern.match(path).hasMatch())
        return false;
    for (const auto &part : path.split(QLatin1Char('/'))) {
        if (part.endsWith(QLatin1Char('.')) || reserved.match(part.section(QLatin1Char('.'), 0, 0).toUpper()).hasMatch())
            return false;
    }
    // Schema 1 is deliberately limited to data consumed by the built-in simulator.
    static const QSet<QString> extensions{QStringLiteral("glb"), QStringLiteral("json"), QStringLiteral("txt"), QStringLiteral("md")};
    return extensions.contains(QFileInfo(path).suffix().toLower());
}

/// A regular file below the directory, reached without following any link.
bool containedFile(const QString &directory, const QString &relative)
{
    if (!safeRelativePath(relative))
        return false;
    QString path = directory;
    for (const auto &part : relative.split(QLatin1Char('/'))) {
        path = QDir(path).filePath(part);
        if (QFileInfo(path).isSymLink())
            return false;
    }
    const QFileInfo file(path);
    const QString root = QFileInfo(directory).canonicalFilePath() + QLatin1Char('/');
    return file.isFile() && file.canonicalFilePath().startsWith(root);
}

/// Absent = empty list; otherwise an array of unique strings.
QStringList strings(const QJsonValue &value, bool *ok)
{
    QStringList result;
    if (value.isUndefined())
        return result;
    if (!value.isArray()) {
        *ok = false;
        return {};
    }
    for (const auto &v : value.toArray()) {
        if (!v.isString() || result.contains(v.toString())) {
            *ok = false;
            return {};
        }
        result.append(v.toString());
    }
    return result;
}

/// Absent (when not required) or a string without control characters. Only multi-line text
/// (descriptions) may contain line feeds; names, publishers and licenses are single lines.
/// A literal null is not "absent": it is invalid, as in docs/addon.schema.json.
bool plainText(const QJsonValue &value, int maxLength, bool required, bool multiline = false)
{
    if (value.isUndefined())
        return !required;
    if (!value.isString())
        return false;
    const QString text = value.toString();
    if ((required && text.trimmed().isEmpty()) || text.size() > maxLength)
        return false;
    for (const QChar c : text)
        if (c.unicode() < 32 && !(multiline && c == QLatin1Char('\n')))
            return false;
    return true;
}

bool version(const QString &text, QVersionNumber *result)
{
    static const QRegularExpression semver(QRegularExpression::anchoredPattern(QStringLiteral("[0-9]+\\.[0-9]+\\.[0-9]+")));
    if (!semver.match(text).hasMatch())
        return false;
    *result = QVersionNumber::fromString(text);
    return !result->isNull();
}

QString sha256(const QString &path, const std::atomic_bool *cancel)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray buffer;
    while (!file.atEnd()) {
        if (cancelled(cancel))
            return {};
        buffer = file.read(1024 * 1024);
        if (buffer.isEmpty() && file.error() != QFileDevice::NoError)
            return {};
        hash.addData(buffer);
    }
    return QString::fromLatin1(hash.result().toHex());
}

/// A complete, self-contained binary glTF 2.0 file (scripts/package-addon.py checks the same):
/// - header: magic "glTF", version 2, total length equal to the file size;
/// - chunks: 4-byte aligned lengths that tile the rest of the file exactly, the first one JSON;
/// - JSON: an object whose asset.version is 2.x; every buffer and image is embedded (no URI or a
///   data: URI), and a buffer without a URI (the GLB's own binary chunk) needs a BIN chunk, the
///   second one, that holds its byteLength.
bool validGlb(const QString &path)
{
    constexpr quint32 kJson = 0x4E4F534A, kBin = 0x004E4942;
    QFile glb(path);
    if (!glb.open(QIODevice::ReadOnly))
        return false;
    const qint64 size = glb.size();
    const QByteArray header = glb.read(12);
    if (header.size() != 12 || !header.startsWith("glTF"))
        return false;
    const auto word = [](const QByteArray &bytes, int offset) { return qFromLittleEndian<quint32>(bytes.constData() + offset); };
    if (word(header, 4) != 2 || static_cast<qint64>(word(header, 8)) != size)
        return false;
    QByteArray json;
    qint64 offset = 12, binLength = -1;
    for (int index = 0; offset < size; ++index) {
        const QByteArray chunk = glb.read(8);
        if (chunk.size() != 8)
            return false;
        const qint64 length = word(chunk, 0);
        const quint32 type = word(chunk, 4);
        if (length % 4 != 0 || offset + 8 + length > size || (index == 0 && (type != kJson || length == 0)))
            return false;
        if (index == 0) {
            json = glb.read(length);
            if (json.size() != length)
                return false;
        } else {
            if (index == 1 && type == kBin)
                binLength = length;
            if (!glb.seek(offset + 8 + length))
                return false;
        }
        offset += 8 + length;
    }
    if (json.isEmpty())
        return false;
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return false;
    const QJsonObject gltf = document.object();
    if (!gltf.value(QLatin1String("asset")).toObject().value(QLatin1String("version")).toString().startsWith(QLatin1String("2.")))
        return false;
    const auto embedded = [](const QJsonValue &uri) { return uri.isString() && uri.toString().startsWith(QLatin1String("data:")); };
    const QJsonArray buffers = gltf.value(QLatin1String("buffers")).toArray();
    for (qsizetype i = 0; i < buffers.size(); ++i) {
        const QJsonObject buffer = buffers.at(i).toObject();
        const QJsonValue uri = buffer.value(QLatin1String("uri"));
        if (uri.isUndefined()) {
            if (i != 0 || binLength < buffer.value(QLatin1String("byteLength")).toInteger(-1))
                return false;
        } else if (!embedded(uri)) {
            return false;
        }
    }
    for (const QJsonValue &image : gltf.value(QLatin1String("images")).toArray()) {
        const QJsonValue uri = image.toObject().value(QLatin1String("uri"));
        if (!uri.isUndefined() && !embedded(uri))
            return false;
    }
    return true;
}

} // namespace

AddonRegistry::AddonRegistry(QString directory, QString appVersion, QObject *parent)
    : QObject(parent)
    , m_directory(QDir::cleanPath(QFileInfo(directory).absoluteFilePath()))
    , m_appVersion(QVersionNumber::fromString(appVersion))
{
    connect(&m_future, &QFutureWatcher<ScanResult>::finished, this, &AddonRegistry::scanFinished);
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(250);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_debounce, qOverload<>(&QTimer::start));
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, &m_debounce, qOverload<>(&QTimer::start));
    connect(&m_debounce, &QTimer::timeout, this, &AddonRegistry::rescan);
    // Native watchers can miss an early event, a folder created later or exceed platform watch
    // limits. A metadata-only fallback (names, sizes, times; no hashing) catches those cases.
    m_poll.setInterval(2000);
    connect(&m_poll, &QTimer::timeout, this, [this] {
        if (!m_scanInFlight && inventory(m_directory) != m_inventory)
            rescan();
    });
    m_poll.start();
    startScan();
}

AddonRegistry::~AddonRegistry()
{
    m_cancel->store(true);
    m_future.waitForFinished();
}

QString AddonRegistry::defaultDirectory()
{
    const QString override = qEnvironmentVariable("ECUSIM_ADDONS_DIR");
    if (!override.isEmpty()) {
        if (QDir::isAbsolutePath(override))
            return override;
        qWarning("ECUSIM_ADDONS_DIR must be an absolute path; using the default add-on folder");
    }
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))
        .filePath(QStringLiteral("EcuDiagSim-AddOns"));
}

bool AddonRegistry::validId(const QString &id)
{
    static const QRegularExpression pattern(QRegularExpression::anchoredPattern(QStringLiteral("[a-z0-9][a-z0-9-]{0,63}")));
    static const QRegularExpression reserved(QRegularExpression::anchoredPattern(QStringLiteral("(con|prn|aux|nul|com[0-9]|lpt[0-9])")));
    return pattern.match(id).hasMatch() && !reserved.match(id).hasMatch();
}

InstalledAddon AddonRegistry::readAddon(const QString &directory, const QVersionNumber &appVersion,
    DigestCache *cache, const std::atomic_bool *cancel)
{
    InstalledAddon addon;
    addon.directory = directory;
    addon.id = QFileInfo(directory).fileName();
    addon.name = addon.id;
    auto fail = [&](const QString &error) {
        addon.error = error;
        addon.vehicles.clear();
        return addon;
    };
    const QDir dir(directory);
    const QString manifestPath = dir.filePath(QStringLiteral("addon.json"));
    if (QFileInfo(directory).isSymLink() || QFileInfo(manifestPath).isSymLink() || linkCount(manifestPath) > 1)
        return fail(QStringLiteral("Linked add-on folders are not supported."));
    QFile input(manifestPath);
    if (!input.open(QIODevice::ReadOnly) || input.size() > kMaxJsonBytes)
        return fail(QStringLiteral("Missing or unreadable add-on manifest."));
    const QByteArray bytes = input.readAll();
    input.close();
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return fail(QStringLiteral("Invalid add-on JSON."));
    const auto o = document.object();
    addon.revision = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    const auto schema = o.value(QLatin1String("schemaVersion"));
    if (schema != QJsonValue(1) && schema != QJsonValue(2))
        return fail(QStringLiteral("Unsupported add-on format. Update the application."));
    addon.name = o.value(QLatin1String("name")).toString(addon.id);
    addon.version = o.value(QLatin1String("version")).toString();
    addon.publisher = o.value(QLatin1String("publisher")).toString();
    addon.description = o.value(QLatin1String("description")).toString();
    addon.license = o.value(QLatin1String("license")).toString();
    if (o.value(QLatin1String("id")).toString() != addon.id || !validId(addon.id))
        return fail(QStringLiteral("The add-on ID must match its installation folder."));
    for (const char *key : {"name", "publisher", "license"})
        if (!plainText(o.value(QLatin1String(key)), kMaxTextLength, true))
            return fail(QStringLiteral("Package %1 is missing or invalid (one line of text).").arg(QLatin1String(key)));
    if (!plainText(o.value(QLatin1String("description")), kMaxDescriptionLength, false, true))
        return fail(QStringLiteral("Package description is invalid."));

    // Compatibility: the format version above, plus an optional application range for
    // behaviour that validation cannot detect.
    QVersionNumber packageVersion, minimum, maximum;
    if (!version(addon.version, &packageVersion))
        return fail(QStringLiteral("Invalid add-on version; use three numbers such as 1.0.0."));
    // Absent = no bound. Present, it must be a version string: null or "" is a mistake.
    const QJsonValue minValue = o.value(QLatin1String("minAppVersion"));
    const QJsonValue maxValue = o.value(QLatin1String("maxAppVersion"));
    const QString min = minValue.toString();
    const QString max = maxValue.toString();
    if ((!minValue.isUndefined() && !version(min, &minimum)) || (!maxValue.isUndefined() && !version(max, &maximum)))
        return fail(QStringLiteral("Invalid application version requirement."));
    if ((!min.isEmpty() && appVersion < minimum) || (!max.isEmpty() && appVersion > maximum))
        return fail(QStringLiteral("This add-on requires application %1.")
                        .arg(max.isEmpty() ? min + QStringLiteral(" or later")
                                : min.isEmpty() ? QStringLiteral("up to ") + max
                                                : min + QStringLiteral(" through ") + max));

    // --- file inventory and integrity ---------------------------------------------------
    const auto files = o.value(QLatin1String("files")).toArray();
    if (files.isEmpty() || files.size() > kMaxFiles)
        return fail(QStringLiteral("Invalid package file inventory."));
    QSet<QString> paths, folded;
    QHash<QString, QString> digests; // path -> verified SHA-256
    qint64 total = 0;
    static const QRegularExpression hex(QRegularExpression::anchoredPattern(QStringLiteral("[0-9a-f]{64}")));
    for (const auto &value : files) {
        const auto entry = value.toObject();
        const QString path = entry.value(QLatin1String("path")).toString();
        const QString checksum = entry.value(QLatin1String("sha256")).toString();
        const qint64 size = entry.value(QLatin1String("size")).toInteger(-1);
        if (!containedFile(directory, path) || path == QLatin1String("addon.json") || folded.contains(path.toCaseFolded())
            || size <= 0 || size > kMaxFileBytes || !hex.match(checksum).hasMatch())
            return fail(QStringLiteral("Unsafe, missing or unsupported package file: ") + path);
        total += size;
        if (total > kMaxPackageBytes)
            return fail(QStringLiteral("Add-on exceeds the 512 MB package limit."));
        const QString absolute = dir.filePath(path);
        if (linkCount(absolute) != 1)
            return fail(QStringLiteral("Hard-linked package content is not supported: ") + path);
        const QFileInfo info(absolute);
        if (info.size() != size)
            return fail(QStringLiteral("Package integrity check failed: ") + path);
        const FileDigest current{size, info.lastModified().toMSecsSinceEpoch(),
            info.metadataChangeTime().toMSecsSinceEpoch(), info.birthTime().toMSecsSinceEpoch(), addon.revision, {}};
        FileDigest digest = cache ? cache->value(absolute) : FileDigest{};
        if (digest.sha256.isEmpty() || digest.size != current.size || digest.modifiedMs != current.modifiedMs
            || digest.changedMs != current.changedMs || digest.bornMs != current.bornMs || digest.revision != current.revision) {
            digest = current;
            digest.sha256 = sha256(absolute, cancel);
            if (cancelled(cancel))
                return fail(QStringLiteral("Scan cancelled."));
            if (cache && !digest.sha256.isEmpty())
                cache->insert(absolute, digest);
        }
        if (digest.sha256 != checksum)
            return fail(QStringLiteral("Package integrity check failed: ") + path);
        paths.insert(path);
        folded.insert(path.toCaseFolded());
        digests.insert(path, checksum);
    }
    // Reject undeclared payloads and links, including executable files alongside the manifest.
    QDirIterator it(directory, QDir::Files | QDir::Dirs | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
        QDirIterator::Subdirectories);
    int seen = 0;
    while (it.hasNext()) {
        const QString path = it.next();
        const QString relative = dir.relativeFilePath(path);
        if (it.fileInfo().isSymLink())
            return fail(QStringLiteral("Unexpected or linked package content."));
        if (it.fileInfo().isDir())
            continue;
        if (++seen > kMaxFiles + 4)
            return fail(QStringLiteral("Unexpected package content."));
        if (relative != QLatin1String("addon.json") && it.fileInfo().fileName() != QLatin1String(".DS_Store")
            && !paths.contains(relative))
            return fail(QStringLiteral("Undeclared package content: ") + relative);
    }
    // Set only once verified: a rejected package never offers a path to open.
    const QString licenseFile = o.value(QLatin1String("licenseFile")).toString();
    if (!paths.contains(licenseFile))
        return fail(QStringLiteral("A packaged license file is required."));

    // --- vehicles --------------------------------------------------------------------------
    const auto vehicles = o.value(QLatin1String("vehicles")).toArray();
    if (vehicles.isEmpty() || vehicles.size() > kMaxVehicles)
        return fail(QStringLiteral("A vehicle add-on must declare 1–32 vehicles."));
    QSet<QString> ids;
    for (const auto &value : vehicles) {
        const auto v = value.toObject();
        AddonVehicle vehicle;
        vehicle.id = v.value(QLatin1String("id")).toString();
        vehicle.name = v.value(QLatin1String("name")).toString();
        vehicle.description = v.value(QLatin1String("description")).toString();
        vehicle.addonId = addon.id;
        vehicle.revision = addon.revision;
        if (!validId(vehicle.id) || vehicle.id == QLatin1String("sedan") || ids.contains(vehicle.id))
            return fail(QStringLiteral("Invalid or duplicate vehicle ID: ") + vehicle.id);
        if (!plainText(v.value(QLatin1String("name")), kMaxTextLength, true)
            || !plainText(v.value(QLatin1String("description")), kMaxDescriptionLength, false, true))
            return fail(QStringLiteral("Invalid vehicle name or description: ") + vehicle.id);
        const QString kind = v.value(QLatin1String("simulation")).toString();
        const auto simulation = VehicleConfig::kindFromId(kind);
        if (!simulation)
            return fail(QStringLiteral("Unsupported simulation \"%1\". Update the application.").arg(kind));
        vehicle.simulation = *simulation;
        if (v.contains(QLatin1String("profile"))) {
            const QString path = v.value(QLatin1String("profile")).toString();
            if (schema != QJsonValue(2) || !paths.contains(path) || !path.endsWith(QLatin1String(".json")))
                return fail(QStringLiteral("Vehicle profiles require schema 2 and a declared JSON file."));
            // Parsed from the same verified bytes as lessons: never a file changed after hashing.
            const auto content = readVerified(dir.filePath(path), digests.value(path), kMaxJsonBytes);
            if (!content)
                return fail(QStringLiteral("Profile %1 is unreadable, changed on disk or larger than 1 MB.").arg(path));
            QJsonParseError parse;
            const auto profileDocument = QJsonDocument::fromJson(*content, &parse);
            QString problem = parse.error == QJsonParseError::NoError && profileDocument.isObject() ? QString() : QStringLiteral("invalid JSON");
            if (problem.isEmpty())
                vehicle.profile = VehicleProfile::parse(profileDocument.object(), *simulation, &problem);
            if (!vehicle.profile)
                return fail(QStringLiteral("Profile %1: %2").arg(path, problem));
        }
        const QString model = v.value(QLatin1String("model")).toString();
        if (!paths.contains(model) || !model.endsWith(QLatin1String(".glb")))
            return fail(QStringLiteral("A declared GLB model is required."));
        vehicle.modelPath = dir.filePath(model);
        vehicle.modelSha256 = digests.value(model);
        if (!validGlb(vehicle.modelPath))
            return fail(QStringLiteral("Not a complete binary glTF 2.0 model: ") + model);
        bool ok = true;
        vehicle.equipmentOptions = strings(v.value(QLatin1String("equipmentOptions")), &ok);
        vehicle.defaultEquipment = strings(v.value(QLatin1String("defaultEquipment")), &ok);
        const auto lessons = strings(v.value(QLatin1String("lessons")), &ok);
        if (!ok)
            return fail(QStringLiteral("Equipment and lessons must be arrays of unique strings."));
        for (const QString &equipment : vehicle.equipmentOptions) {
            const auto item = VehicleConfig::fromId(equipment);
            if (!item || !VehicleConfig::info(*item)->implemented || !VehicleConfig::supports(vehicle.simulation, *item))
                return fail(QStringLiteral("Equipment \"%1\" is unknown or not available for a %2. Update the application?")
                                .arg(equipment, kind));
        }
        for (const QString &equipment : vehicle.defaultEquipment)
            if (!vehicle.equipmentOptions.contains(equipment))
                return fail(QStringLiteral("Default equipment must be one of the vehicle's options."));
        if (lessons.size() > kMaxLessons)
            return fail(QStringLiteral("A vehicle may declare at most 128 lessons."));
        for (const QString &lesson : lessons) {
            if (!paths.contains(lesson) || !lesson.endsWith(QLatin1String(".json")))
                return fail(QStringLiteral("Undeclared lesson file: ") + lesson);
            AddonLesson info;
            info.path = dir.filePath(lesson);
            info.sha256 = digests.value(lesson);
            const auto content = readVerified(info.path, info.sha256, kMaxJsonBytes);
            if (!content)
                return fail(QStringLiteral("Lesson %1 is unreadable, changed on disk or larger than 1 MB.").arg(lesson));
            const auto lessonDocument = QJsonDocument::fromJson(*content);
            if (!lessonDocument.isObject())
                return fail(QStringLiteral("Lesson %1 has invalid JSON.").arg(lesson));
            const auto l = lessonDocument.object();
            info.name = l.value(QLatin1String("name")).toString();
            info.description = l.value(QLatin1String("description")).toString();
            info.guide = l.value(QLatin1String("lesson")).toString();
            info.level = l.value(QLatin1String("level")).toString();
            info.steps = static_cast<int>(l.value(QLatin1String("steps")).toArray().size());
            bool listsOk = true;
            info.topics = strings(l.value(QLatin1String("topics")), &listsOk);
            info.equipment = strings(l.value(QLatin1String("equipment")), &listsOk);
            info.simulations = strings(l.value(QLatin1String("simulations")), &listsOk);
            if (!listsOk || !plainText(l.value(QLatin1String("name")), kMaxTextLength, true) || info.steps == 0)
                return fail(QStringLiteral("Lesson %1 needs a name, steps and valid lists.").arg(lesson));
            if (!info.simulations.contains(kind))
                return fail(QStringLiteral("Lesson %1 must list \"%2\" in its \"simulations\".").arg(lesson, kind));
            for (const QString &equipment : info.equipment)
                if (!vehicle.equipmentOptions.contains(equipment))
                    return fail(QStringLiteral("Lesson %1 requires equipment outside this vehicle's options.").arg(lesson));
            vehicle.lessons.append(info);
        }
        ids.insert(vehicle.id);
        addon.vehicles.append(vehicle);
    }
    addon.licenseFile = dir.filePath(licenseFile);
    addon.licenseSha256 = digests.value(licenseFile);
    return addon;
}

std::optional<QByteArray> AddonRegistry::readVerified(const QString &path, const QString &sha256, qint64 maxBytes)
{
    static const QRegularExpression hex(QRegularExpression::anchoredPattern(QStringLiteral("[0-9a-f]{64}")));
    const QFileInfo info(path);
    QFile file(path);
    if (!hex.match(sha256).hasMatch() || info.isSymLink() || !info.isFile() || !file.open(QIODevice::ReadOnly))
        return std::nullopt;
    const qint64 size = file.size();
    if (size < 0 || size > maxBytes)
        return std::nullopt;
    QByteArray bytes = file.read(size);
    if (bytes.size() != size || !file.atEnd() || file.error() != QFileDevice::NoError)
        return std::nullopt;
    if (QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) != sha256)
        return std::nullopt;
    return bytes;
}

AddonRegistry::ScanResult AddonRegistry::scan(QString directory, QVersionNumber appVersion, DigestCache cache,
    std::shared_ptr<std::atomic_bool> cancel)
{
    ScanResult result;
    // Taken first: a change during the scan then differs from it and triggers another scan.
    result.inventory = inventory(directory);
    QMap<QString, int> vehicleCount;
    const QDir root(directory);
    for (const auto &entry : root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        // Installers' hidden staging, backup and removal folders are never catalogs.
        if (!validId(entry.fileName()) || !QFileInfo::exists(QDir(entry.absoluteFilePath()).filePath(QStringLiteral("addon.json"))))
            continue;
        InstalledAddon addon = readAddon(entry.absoluteFilePath(), appVersion, &cache, cancel.get());
        if (cancel->load()) {
            result.cancelled = true;
            return result;
        }
        for (const auto &vehicle : addon.vehicles)
            ++vehicleCount[vehicle.id];
        result.addons.append(addon);
    }
    for (auto &addon : result.addons) {
        for (const auto &vehicle : addon.vehicles)
            if (vehicleCount.value(vehicle.id) > 1)
                addon.error = QStringLiteral("Vehicle ID %1 conflicts with another installed add-on.").arg(vehicle.id);
        if (!addon.valid())
            addon.vehicles.clear();
    }
    // Forget digests of files that no longer exist.
    for (auto it = cache.begin(); it != cache.end();)
        it = QFileInfo::exists(it.key()) ? std::next(it) : cache.erase(it);
    result.cache = std::move(cache);
    return result;
}

QString AddonRegistry::inventory(const QString &directory)
{
    QString result;
    for (const auto &dir : QDir(directory).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        if (!validId(dir.fileName()) || !QFileInfo::exists(QDir(dir.absoluteFilePath()).filePath(QStringLiteral("addon.json"))))
            continue;
        result += dir.fileName() + QLatin1Char(';');
        if (dir.isSymLink()) {
            result += QLatin1String("link;");
            continue;
        }
        QDirIterator it(dir.absoluteFilePath(), QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
        int count = 0;
        while (it.hasNext() && ++count <= kMaxFiles + 4) {
            it.next();
            const auto file = it.fileInfo();
            result += it.filePath() + QLatin1Char(':') + QString::number(file.size()) + QLatin1Char(':')
                + QString::number(file.lastModified().toMSecsSinceEpoch()) + QLatin1Char(';');
        }
    }
    return result;
}

QString AddonRegistry::fingerprint(const QList<InstalledAddon> &addons)
{
    QString result;
    for (const auto &addon : addons) {
        result += addon.id + QLatin1Char('|') + addon.revision + QLatin1Char('|') + addon.error;
        for (const auto &vehicle : addon.vehicles)
            result += QLatin1Char('|') + vehicle.id;
        result += QLatin1Char(';');
    }
    return result;
}

void AddonRegistry::rescan()
{
    m_debounce.stop();
    if (m_scanInFlight)
        m_rescanRequested = true;
    else
        startScan();
}

void AddonRegistry::startScan()
{
    m_rescanRequested = false;
    m_scanInFlight = true;
    m_cancel = std::make_shared<std::atomic_bool>(false);
    m_future.setFuture(QtConcurrent::run(&AddonRegistry::scan, m_directory, m_appVersion, m_cache, m_cancel));
}

void AddonRegistry::scanFinished()
{
    m_scanInFlight = false;
    const ScanResult result = m_future.result();
    // uninstall() may cancel a scan that had already finished: its result can still list the
    // removed package, so it is discarded like a scan that saw the cancellation.
    if (result.cancelled || m_cancel->load()) {
        if (m_rescanRequested)
            startScan();
        return;
    }
    const bool first = !m_scanned;
    const bool different = fingerprint(result.addons) != fingerprint(m_addons);
    m_scanned = true;
    m_addons = result.addons;
    m_cache = result.cache;
    m_inventory = result.inventory;
    watch();
    if (m_rescanRequested)
        startScan();
    if (first || different)
        emit changed();
}

bool AddonRegistry::waitForScan(int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    if (m_debounce.isActive())
        rescan();
    while (m_scanInFlight || m_rescanRequested) {
        if (!m_scanInFlight)
            startScan();
        const qint64 remaining = timeoutMs - timer.elapsed();
        if (remaining <= 0)
            return false;
        // Wait for the result in an event loop, never in a blocking call: a worker stuck in
        // file I/O cannot hold the caller beyond the deadline. scanFinished() runs first (it
        // was connected first), then the loop ends.
        QEventLoop loop;
        QTimer deadline;
        deadline.setSingleShot(true);
        connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
        const auto finished = connect(&m_future, &QFutureWatcher<ScanResult>::finished, &loop, &QEventLoop::quit);
        deadline.start(static_cast<int>(remaining));
        if (m_scanInFlight)
            loop.exec(QEventLoop::ExcludeUserInputEvents);
        disconnect(finished);
    }
    return true;
}

void AddonRegistry::watch()
{
    // Only the root: installers publish, replace and remove packages by renaming entries in it.
    // Watching package folders would hold directory handles (Windows) that go stale on every
    // such rename; in-place edits of package files are found by the metadata poll instead.
    if (!m_watcher.directories().isEmpty())
        m_watcher.removePaths(m_watcher.directories());
    if (!m_watcher.files().isEmpty())
        m_watcher.removePaths(m_watcher.files());
    if (QFileInfo(m_directory).isDir())
        m_watcher.addPath(m_directory);
}

const AddonVehicle *AddonRegistry::vehicle(const QString &id) const
{
    for (const auto &addon : m_addons)
        for (const auto &vehicle : addon.vehicles)
            if (vehicle.id == id)
                return &vehicle;
    return nullptr;
}

int AddonRegistry::installedCount() const
{
    int count = 0;
    for (const auto &addon : m_addons)
        if (addon.valid())
            ++count;
    return count;
}

QString AddonRegistry::uninstall(const QString &id)
{
    if (!validId(id))
        return QStringLiteral("Invalid add-on ID.");
    qsizetype index = -1;
    for (qsizetype i = 0; i < m_addons.size(); ++i)
        if (m_addons.at(i).id == id)
            index = i;
    if (index < 0)
        return QStringLiteral("This add-on is no longer installed.");
    const QString path = m_addons.at(index).directory;
    if (QFileInfo(path).isSymLink() || QFileInfo(path).canonicalPath() != QFileInfo(m_directory).canonicalFilePath())
        return QStringLiteral("Refusing to remove an add-on outside the installation folder.");
    // Held until the folder is gone: an installer started meanwhile waits or refuses to run, and
    // a running one is never interleaved with (it could publish the package again afterwards).
    const InstallerLock lock(m_directory, id);
    if (!lock.acquired())
        return QStringLiteral("An installer for this add-on is running. Try again when it has finished.");
    // Rename first so a running scan never exposes a half-uninstalled add-on.
    const QString trash = QDir(m_directory).filePath(QStringLiteral(".removed-") + id);
    if (QFileInfo(trash).isSymLink())
        return QStringLiteral("Refusing to follow a linked removal folder.");
    if (QFileInfo::exists(trash) && !QDir(trash).removeRecursively())
        return QStringLiteral("Cannot clear a previous add-on removal in ") + trash;
    const QString prefix = path + QLatin1Char('/');
    if (m_scanInFlight) {
        m_cancel->store(true); // its result may still contain this package
        m_rescanRequested = true;
    }
    if (!QDir().rename(path, trash)) {
        return QStringLiteral("Cannot remove this add-on. Close any application using its files and retry.");
    }
    const bool deleted = QDir(trash).removeRecursively();
    m_addons.removeAt(index);
    for (auto it = m_cache.begin(); it != m_cache.end();)
        it = it.key().startsWith(prefix) ? m_cache.erase(it) : std::next(it);
    emit changed();
    rescan();
    return deleted ? QString() : QStringLiteral("Add-on disabled; some files are still in use. They remain in ") + trash;
}

} // namespace ecusim
