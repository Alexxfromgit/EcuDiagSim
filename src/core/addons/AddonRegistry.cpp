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
#include <QtConcurrent/QtConcurrentRun>
#include <QtEndian>

namespace ecusim {
namespace {
using namespace addonlimits;

bool cancelled(const std::atomic_bool *cancel) { return cancel && cancel->load(); }

bool safeRelativePath(const QString &path)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]*(/[A-Za-z0-9][A-Za-z0-9._-]*)*$"));
    static const QRegularExpression reserved(QStringLiteral("^(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])$"));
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

bool plainText(const QJsonValue &value, int maxLength, bool required)
{
    if (value.isUndefined())
        return !required;
    if (!value.isString())
        return false;
    const QString text = value.toString();
    if ((required && text.trimmed().isEmpty()) || text.size() > maxLength)
        return false;
    for (const QChar c : text)
        if (c.unicode() < 32 && c != QLatin1Char('\n'))
            return false;
    return true;
}

bool version(const QString &text, QVersionNumber *result)
{
    static const QRegularExpression semver(QStringLiteral("^[0-9]+\\.[0-9]+\\.[0-9]+$"));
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

/// A complete binary glTF 2.0 container: magic, version 2 and a length equal to the file size.
bool validGlb(const QString &path)
{
    QFile glb(path);
    if (!glb.open(QIODevice::ReadOnly) || glb.size() < 20)
        return false;
    const QByteArray header = glb.read(12);
    if (header.size() != 12 || !header.startsWith("glTF"))
        return false;
    const auto word = [&](int offset) { return qFromLittleEndian<quint32>(header.constData() + offset); };
    return word(4) == 2 && static_cast<qint64>(word(8)) == glb.size();
}

QJsonObject readJsonObject(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxJsonBytes) {
        *error = QStringLiteral("unreadable or larger than 1 MB");
        return {};
    }
    QJsonParseError parse;
    const auto document = QJsonDocument::fromJson(file.readAll(), &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) {
        *error = QStringLiteral("invalid JSON");
        return {};
    }
    return document.object();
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
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9][a-z0-9-]{0,63}$"));
    static const QRegularExpression reserved(QStringLiteral("^(con|prn|aux|nul|com[0-9]|lpt[0-9])$"));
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
    if (QFileInfo(directory).isSymLink() || QFileInfo(manifestPath).isSymLink())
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
            return fail(QStringLiteral("Package %1 is missing or invalid.").arg(QLatin1String(key)));
    if (!plainText(o.value(QLatin1String("description")), kMaxDescriptionLength, false))
        return fail(QStringLiteral("Package description is invalid."));

    // Compatibility: the format version above, plus an optional application range for
    // behaviour that validation cannot detect.
    QVersionNumber packageVersion, minimum, maximum;
    if (!version(addon.version, &packageVersion))
        return fail(QStringLiteral("Invalid add-on version; use three numbers such as 1.0.0."));
    const QString min = o.value(QLatin1String("minAppVersion")).toString();
    const QString max = o.value(QLatin1String("maxAppVersion")).toString();
    if ((!min.isEmpty() && !version(min, &minimum)) || (!max.isEmpty() && !version(max, &maximum)))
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
    qint64 total = 0;
    static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{64}$"));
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
        const QFileInfo info(absolute);
        if (info.size() != size)
            return fail(QStringLiteral("Package integrity check failed: ") + path);
        const qint64 modified = info.lastModified().toMSecsSinceEpoch();
        FileDigest digest = cache ? cache->value(absolute) : FileDigest{};
        if (digest.size != size || digest.modifiedMs != modified || digest.sha256.isEmpty()) {
            digest = {size, modified, sha256(absolute, cancel)};
            if (cancelled(cancel))
                return fail(QStringLiteral("Scan cancelled."));
            if (cache && !digest.sha256.isEmpty())
                cache->insert(absolute, digest);
        }
        if (digest.sha256 != checksum)
            return fail(QStringLiteral("Package integrity check failed: ") + path);
        paths.insert(path);
        folded.insert(path.toCaseFolded());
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
    addon.licenseFile = o.value(QLatin1String("licenseFile")).toString();
    if (!paths.contains(addon.licenseFile))
        return fail(QStringLiteral("A packaged license file is required."));
    addon.licenseFile = dir.filePath(addon.licenseFile);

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
            || !plainText(v.value(QLatin1String("description")), kMaxDescriptionLength, false))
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
            QString problem;
            const auto profile = readJsonObject(dir.filePath(path), &problem);
            if (problem.isEmpty()) vehicle.profile = VehicleProfile::parse(profile, *simulation, &problem);
            if (!vehicle.profile) return fail(QStringLiteral("Profile %1: %2").arg(path, problem));
        }
        const QString model = v.value(QLatin1String("model")).toString();
        if (!paths.contains(model) || !model.endsWith(QLatin1String(".glb")))
            return fail(QStringLiteral("A declared GLB model is required."));
        vehicle.modelPath = dir.filePath(model);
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
            QString problem;
            const QJsonObject l = readJsonObject(dir.filePath(lesson), &problem);
            if (!problem.isEmpty())
                return fail(QStringLiteral("Lesson %1: %2.").arg(lesson, problem));
            AddonLesson info;
            info.path = dir.filePath(lesson);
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
    return addon;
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
        if (timer.elapsed() > timeoutMs)
            return false;
        if (!m_scanInFlight)
            startScan();
        m_future.waitForFinished();
        QCoreApplication::sendPostedEvents(&m_future);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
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
