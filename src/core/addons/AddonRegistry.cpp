#include "addons/AddonRegistry.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QVersionNumber>

namespace ecusim {
namespace {
constexpr qint64 kMaxFile = 150 * 1024 * 1024;
constexpr qint64 kMaxPackage = 512 * 1024 * 1024;

bool safeRelativePath(const QString &path)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]*(/[A-Za-z0-9][A-Za-z0-9._-]*)*$"));
    if (path.size() > 200 || !pattern.match(path).hasMatch()) return false;
    for (const auto &part : path.split(QLatin1Char('/'))) {
        if (part == QLatin1String(".") || part == QLatin1String("..") || part.endsWith(QLatin1Char('.'))) return false;
        const auto stem = part.section(QLatin1Char('.'), 0, 0).toUpper();
        static const QRegularExpression reserved(QStringLiteral("^(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])$"));
        if (reserved.match(stem).hasMatch()) return false;
    }
    // First format is deliberately limited to data consumed by the built-in simulator.
    static const QSet<QString> extensions{QStringLiteral("glb"), QStringLiteral("json"), QStringLiteral("txt"), QStringLiteral("md")};
    return extensions.contains(QFileInfo(path).suffix().toLower());
}

bool containedFile(const QString &directory, const QString &relative)
{
    if (!safeRelativePath(relative)) return false;
    QString path = directory;
    for (const auto &part : relative.split(QLatin1Char('/'))) {
        path = QDir(path).filePath(part);
        if (QFileInfo(path).isSymLink()) return false;
    }
    const QFileInfo file(path);
    const QString root = QFileInfo(directory).canonicalFilePath() + QLatin1Char('/');
    return file.isFile() && file.canonicalFilePath().startsWith(root);
}

QStringList strings(const QJsonValue &value, bool *ok)
{
    QStringList result;
    if (!value.isArray()) { *ok = false; return result; }
    for (const auto &v : value.toArray()) {
        if (!v.isString() || result.contains(v.toString())) { *ok = false; return {}; }
        result.append(v.toString());
    }
    return result;
}

bool version(const QString &text, QVersionNumber *result)
{
    static const QRegularExpression semver(QStringLiteral("^[0-9]+\\.[0-9]+\\.[0-9]+$"));
    if (!semver.match(text).hasMatch()) return false;
    *result = QVersionNumber::fromString(text);
    return !result->isNull();
}
} // namespace

AddonRegistry::AddonRegistry(QString directory, QString appVersion, QObject *parent)
    : QObject(parent), m_directory(QDir::cleanPath(QFileInfo(directory).absoluteFilePath())), m_appVersion(std::move(appVersion))
{
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(250);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_debounce, qOverload<>(&QTimer::start));
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, &m_debounce, qOverload<>(&QTimer::start));
    connect(&m_debounce, &QTimer::timeout, this, &AddonRegistry::rescan);
    rescan();
    // Native watchers can miss an early event or exceed platform watch limits. A metadata-only
    // fallback catches those cases without repeatedly hashing large, unchanged model files.
    m_poll.setInterval(2000);
    connect(&m_poll, &QTimer::timeout, this, [this] { if (inventory() != m_inventory) rescan(); });
    m_poll.start();
}

QString AddonRegistry::defaultDirectory()
{
    const QString override = qEnvironmentVariable("ECUSIM_ADDONS_DIR");
    return override.isEmpty() ? QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))
        .filePath(QStringLiteral("EcuDiagSim-AddOns")) : override;
}

bool AddonRegistry::validId(const QString &id)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9][a-z0-9-]{0,63}$"));
    static const QRegularExpression reserved(QStringLiteral("^(con|prn|aux|nul|com[0-9]|lpt[0-9])$"));
    return pattern.match(id).hasMatch() && !reserved.match(id).hasMatch();
}

QString AddonRegistry::simulationId(VehicleProfile profile)
{
    switch (profile) {
    case VehicleProfile::Civic: return QStringLiteral("manual-car");
    case VehicleProfile::Motorcycle: return QStringLiteral("motorcycle");
    default: return QStringLiteral("automatic-car");
    }
}

InstalledAddon AddonRegistry::readAddon(const QString &directory) const
{
    InstalledAddon addon;
    addon.directory = directory;
    addon.id = QFileInfo(directory).fileName();
    addon.name = addon.id;
    auto fail = [&](const QString &error) { addon.error = error; addon.vehicles.clear(); return addon; };
    const QString manifest = QDir(directory).filePath(QStringLiteral("addon.json"));
    QFile input(manifest);
    if (QFileInfo(directory).isSymLink() || QFileInfo(manifest).isSymLink() || !input.open(QIODevice::ReadOnly)
        || input.size() > 1024 * 1024) return fail(QStringLiteral("Missing or unreadable add-on manifest."));
    const QByteArray bytes = input.readAll();
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) return fail(QStringLiteral("Invalid add-on JSON."));
    const auto o = document.object();
    addon.name = o.value(QLatin1String("name")).toString(addon.id);
    addon.version = o.value(QLatin1String("version")).toString();
    addon.publisher = o.value(QLatin1String("publisher")).toString();
    addon.description = o.value(QLatin1String("description")).toString();
    addon.license = o.value(QLatin1String("license")).toString();
    addon.revision = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    if (o.value(QLatin1String("schemaVersion")).toInt() != 1) return fail(QStringLiteral("Unsupported add-on format. Update the application."));
    if (o.value(QLatin1String("id")).toString() != addon.id || !validId(addon.id)) return fail(QStringLiteral("The add-on ID must match its installation folder."));
    QVersionNumber packageVersion, minimum, maximum;
    if (!version(addon.version, &packageVersion) || !version(o.value(QLatin1String("minAppVersion")).toString(), &minimum))
        return fail(QStringLiteral("Invalid add-on or application version requirement."));
    const auto application = QVersionNumber::fromString(m_appVersion);
    const QString max = o.value(QLatin1String("maxAppVersion")).toString();
    if ((!max.isEmpty() && !version(max, &maximum)) || application < minimum || (!max.isEmpty() && application > maximum))
        return fail(QStringLiteral("This add-on requires application %1%2.").arg(minimum.toString(), max.isEmpty() ? QStringLiteral(" or later") : QStringLiteral(" through ") + max));
    const auto files = o.value(QLatin1String("files")).toArray();
    if (files.isEmpty() || files.size() > 256) return fail(QStringLiteral("Invalid package file inventory."));
    QSet<QString> paths, folded;
    qint64 total = 0;
    for (const auto &value : files) {
        const auto entry = value.toObject();
        const QString path = entry.value(QLatin1String("path")).toString();
        const QString checksum = entry.value(QLatin1String("sha256")).toString();
        const qint64 size = entry.value(QLatin1String("size")).toInteger(-1);
        static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{64}$"));
        if (!containedFile(directory, path) || path == QLatin1String("addon.json") || folded.contains(path.toCaseFolded())
            || size <= 0 || size > kMaxFile || !hex.match(checksum).hasMatch())
            return fail(QStringLiteral("Unsafe, missing or unsupported package file: ") + path);
        total += size;
        if (total > kMaxPackage) return fail(QStringLiteral("Add-on exceeds the 512 MB package limit."));
        QFile file(QDir(directory).filePath(path));
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!file.open(QIODevice::ReadOnly) || file.size() != size || !hash.addData(&file)
            || QString::fromLatin1(hash.result().toHex()) != checksum)
            return fail(QStringLiteral("Package integrity check failed: ") + path);
        paths.insert(path); folded.insert(path.toCaseFolded());
    }
    // Reject undeclared payloads and links, including executable files alongside the manifest.
    QDirIterator it(directory, QDir::Files | QDir::Dirs | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    int seen = 0;
    while (it.hasNext()) {
        const QString path = it.next();
        const QString relative = QDir(directory).relativeFilePath(path);
        if (it.fileInfo().isSymLink()) return fail(QStringLiteral("Unexpected or linked package content."));
        if (it.fileInfo().isDir()) continue;
        if (++seen > 260) return fail(QStringLiteral("Unexpected package content."));
        if (relative != QLatin1String("addon.json") && it.fileInfo().fileName() != QLatin1String(".DS_Store") && !paths.contains(relative))
            return fail(QStringLiteral("Undeclared package content: ") + relative);
    }
    const QString licenseFile = o.value(QLatin1String("licenseFile")).toString();
    if (addon.name.isEmpty() || addon.publisher.isEmpty() || addon.license.isEmpty() || !paths.contains(licenseFile))
        return fail(QStringLiteral("Package name, publisher and license information are required."));
    const auto vehicles = o.value(QLatin1String("vehicles")).toArray();
    if (vehicles.isEmpty() || vehicles.size() > 32) return fail(QStringLiteral("A vehicle add-on must declare 1–32 vehicles."));
    QSet<QString> ids;
    for (const auto &value : vehicles) {
        const auto v = value.toObject();
        AddonVehicle vehicle;
        vehicle.id = v.value(QLatin1String("id")).toString();
        vehicle.name = v.value(QLatin1String("name")).toString();
        vehicle.description = v.value(QLatin1String("description")).toString();
        vehicle.addonId = addon.id; vehicle.revision = addon.revision;
        const QString kind = v.value(QLatin1String("simulation")).toString();
        if (!validId(vehicle.id) || vehicle.id == QLatin1String("sedan") || ids.contains(vehicle.id) || vehicle.name.isEmpty())
            return fail(QStringLiteral("Invalid or duplicate vehicle ID."));
        if (kind == QLatin1String("manual-car")) vehicle.simulation = VehicleProfile::Civic;
        else if (kind == QLatin1String("motorcycle")) vehicle.simulation = VehicleProfile::Motorcycle;
        else if (kind != QLatin1String("automatic-car")) return fail(QStringLiteral("Unsupported simulation type: ") + kind);
        const QString model = v.value(QLatin1String("model")).toString();
        if (!paths.contains(model) || !model.endsWith(QLatin1String(".glb"))) return fail(QStringLiteral("A declared GLB model is required."));
        vehicle.modelPath = QDir(directory).filePath(model);
        QFile glb(vehicle.modelPath);
        if (!glb.open(QIODevice::ReadOnly) || glb.size() < 20 || glb.read(4) != QByteArray("glTF"))
            return fail(QStringLiteral("Invalid binary glTF model: ") + model);
        bool ok = true;
        vehicle.equipmentOptions = strings(v.value(QLatin1String("equipmentOptions")), &ok);
        vehicle.defaultEquipment = strings(v.value(QLatin1String("defaultEquipment")), &ok);
        const auto lessons = strings(v.value(QLatin1String("lessons")), &ok);
        VehicleConfig config; config.setProfile(vehicle.simulation);
        for (const QString &equipment : vehicle.equipmentOptions) {
            const auto item = VehicleConfig::fromId(equipment);
            if (!item || !config.supports(*item) || !VehicleConfig::info(*item)->implemented) ok = false;
        }
        for (const QString &equipment : vehicle.defaultEquipment) if (!vehicle.equipmentOptions.contains(equipment)) ok = false;
        if (!ok || lessons.size() > 128) return fail(QStringLiteral("Invalid equipment or lesson declarations."));
        for (const QString &lesson : lessons) {
            if (!paths.contains(lesson) || !lesson.endsWith(QLatin1String(".json"))) return fail(QStringLiteral("Undeclared lesson file."));
            QFile file(QDir(directory).filePath(lesson));
            if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) return fail(QStringLiteral("Unreadable lesson."));
            QJsonParseError parse;
            const auto lessonDoc = QJsonDocument::fromJson(file.readAll(), &parse);
            if (!lessonDoc.isObject() || parse.error != QJsonParseError::NoError) return fail(QStringLiteral("Invalid lesson JSON."));
            for (const auto &equipment : lessonDoc.object().value(QLatin1String("equipment")).toArray())
                if (!vehicle.equipmentOptions.contains(equipment.toString())) return fail(QStringLiteral("Lesson requires equipment outside this vehicle's options."));
            vehicle.lessons.append(file.fileName());
        }
        ids.insert(vehicle.id); addon.vehicles.append(vehicle);
    }
    return addon;
}

void AddonRegistry::rescan()
{
    m_debounce.stop();
    if (!m_watcher.directories().isEmpty()) m_watcher.removePaths(m_watcher.directories());
    if (!m_watcher.files().isEmpty()) m_watcher.removePaths(m_watcher.files());
    m_addons.clear();
    QDir().mkpath(m_directory);
    const QDir root(m_directory);
    QMap<QString, int> ids;
    for (const auto &directory : root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        if (!validId(directory.fileName())) continue; // installers' hidden staging/backup folders
        if (!QFileInfo::exists(QDir(directory.absoluteFilePath()).filePath(QStringLiteral("addon.json")))) continue;
        auto addon = readAddon(directory.absoluteFilePath());
        if (addon.valid()) for (const auto &vehicle : addon.vehicles) ++ids[vehicle.id];
        m_addons.append(addon);
    }
    QStringList watches{m_directory};
    for (auto &addon : m_addons) {
        for (const auto &vehicle : addon.vehicles) if (ids.value(vehicle.id) > 1) addon.error = QStringLiteral("Vehicle ID conflicts with another installed add-on.");
        if (!addon.valid()) addon.vehicles.clear();
        if (!QFileInfo(addon.directory).isSymLink()) {
            watches << addon.directory;
            const QString manifest = QDir(addon.directory).filePath(QStringLiteral("addon.json"));
            if (QFileInfo::exists(manifest)) watches << manifest;
            for (const auto &vehicle : addon.vehicles) watches << vehicle.modelPath << vehicle.lessons;
        }
    }
    m_watcher.addPaths(watches);
    m_inventory = inventory();
    emit changed();
}

QString AddonRegistry::inventory() const
{
    QString result;
    for (const auto &dir : QDir(m_directory).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        if (!validId(dir.fileName())) continue;
        if (!QFileInfo::exists(QDir(dir.absoluteFilePath()).filePath(QStringLiteral("addon.json")))) continue;
        result += dir.fileName() + QLatin1Char(';');
        if (dir.isSymLink()) { result += QLatin1String("link;"); continue; }
        QDirIterator it(dir.absoluteFilePath(), QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
        int count = 0;
        while (it.hasNext() && ++count <= 260) {
            it.next(); const auto file = it.fileInfo();
            result += it.filePath() + QLatin1Char(':') + QString::number(file.size()) + QLatin1Char(':')
                + QString::number(file.lastModified().toMSecsSinceEpoch()) + QLatin1Char(';');
        }
    }
    return result;
}

const AddonVehicle *AddonRegistry::vehicle(const QString &id) const
{
    for (const auto &addon : m_addons) for (const auto &vehicle : addon.vehicles) if (vehicle.id == id) return &vehicle;
    return nullptr;
}

int AddonRegistry::installedCount() const
{
    int count = 0;
    for (const auto &addon : m_addons) if (addon.valid()) ++count;
    return count;
}

QString AddonRegistry::uninstall(const QString &id)
{
    if (!validId(id)) return QStringLiteral("Invalid add-on ID.");
    const InstalledAddon *found = nullptr;
    for (const auto &addon : m_addons) if (addon.id == id) { found = &addon; break; }
    if (!found) return QStringLiteral("This add-on is no longer installed.");
    const QString path = found->directory;
    if (QFileInfo(path).isSymLink() || QFileInfo(path).canonicalPath() != QFileInfo(m_directory).canonicalFilePath())
        return QStringLiteral("Refusing to remove an add-on outside the installation folder.");
    // Rename first so a running scan never exposes a half-uninstalled add-on.
    const QString trash = QDir(m_directory).filePath(QStringLiteral(".removed-") + id);
    if (QFileInfo(trash).isSymLink()) return QStringLiteral("Refusing to follow a linked removal folder.");
    if (QFileInfo::exists(trash) && !QDir(trash).removeRecursively()) return QStringLiteral("Cannot clear a previous add-on removal.");
    if (!QDir().rename(path, trash)) return QStringLiteral("Cannot remove this add-on. Close any application using its files and retry.");
    const bool deleted = QDir(trash).removeRecursively();
    rescan();
    return deleted ? QString() : QStringLiteral("Add-on disabled; some files are still in use. They remain in ") + trash;
}
} // namespace ecusim
