#pragma once
// Synthetic add-on packages for tests: no third-party vehicle assets.
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>

constexpr quint32 kGlbJson = 0x4e4f534a, kGlbBin = 0x004e4942;

/// A binary glTF file (tests/test_addon_packaging.py builds the same bytes): the JSON chunk,
/// declared jsonOverrun bytes longer than it is, then an optional BIN chunk; extraLength makes
/// the header declare more bytes than the file has.
inline QByteArray addonTestGlbWith(QByteArray json, quint32 firstType = kGlbJson, const QByteArray &binary = {},
    quint32 version = 2, quint32 extraLength = 0, quint32 jsonOverrun = 0, bool withBinary = false)
{
    while (json.size() % 4)
        json.append(' ');
    QByteArray body;
    auto append = [](QByteArray &bytes, quint32 value) {
        char word[4];
        qToLittleEndian(value, word);
        bytes.append(word, 4);
    };
    append(body, static_cast<quint32>(json.size()) + jsonOverrun);
    append(body, firstType);
    body += json;
    if (withBinary) {
        QByteArray padded = binary;
        while (padded.size() % 4)
            padded.append('\0');
        append(body, static_cast<quint32>(padded.size()));
        append(body, kGlbBin);
        body += padded;
    }
    QByteArray bytes("glTF");
    append(bytes, version);
    append(bytes, 12 + static_cast<quint32>(body.size()) + extraLength);
    return bytes + body;
}

/// A minimal complete binary glTF 2.0 file; extraLength declares more bytes than present,
/// padding enlarges the JSON chunk (large models for timing tests).
inline QByteArray addonTestGlb(quint32 version = 2, quint32 extraLength = 0, qsizetype padding = 0)
{
    QByteArray json = R"({"asset":{"version":"2.0"},"scenes":[{}],"scene":0})";
    json.append(QByteArray(padding, ' '));
    return addonTestGlbWith(json, kGlbJson, {}, version, extraLength);
}

/// Adds the packager's "files" inventory (every file but the manifest) and writes addon.json.
inline void writeAddonManifest(const QString &directory, QJsonObject manifest)
{
    QJsonArray files;
    QDirIterator it(directory, QDir::Files, QDirIterator::Subdirectories);
    QStringList paths;
    while (it.hasNext())
        paths << QDir(directory).relativeFilePath(it.next());
    paths.sort();
    for (const QString &path : paths) {
        if (path == QLatin1String("addon.json"))
            continue;
        QFile file(QDir(directory).filePath(path));
        if (!file.open(QIODevice::ReadOnly))
            qFatal("Cannot read add-on fixture file");
        const QByteArray bytes = file.readAll();
        files.append(QJsonObject{{"path", path}, {"size", bytes.size()},
            {"sha256", QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())}});
    }
    manifest["files"] = files;
    QFile file(QDir(directory).filePath(QStringLiteral("addon.json")));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        qFatal("Cannot write add-on manifest");
    file.write(QJsonDocument(manifest).toJson());
}

inline void writeAddonFile(const QString &directory, const QString &path, const QByteArray &bytes)
{
    const QString target = QDir(directory).filePath(path);
    QDir().mkpath(QFileInfo(target).absolutePath());
    QFile file(target);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(bytes) != bytes.size())
        qFatal("Cannot write add-on fixture");
}

/// One installed package with one vehicle of the given simulation and, optionally, one lesson.
inline QString writeAddonFixture(const QString &root, const QString &id, const QString &vehicleId, const QString &kind,
    const QByteArray &model = addonTestGlb(), bool withLesson = false)
{
    const QString directory = QDir(root).filePath(id);
    QDir().mkpath(directory);
    writeAddonFile(directory, QStringLiteral("model.glb"), model);
    writeAddonFile(directory, QStringLiteral("LICENSE.txt"), QByteArray("Synthetic test data, no third-party vehicle assets.\n"));
    QJsonArray lessons;
    if (withLesson) {
        const QJsonObject lesson{{"name", "Packaged lesson for " + vehicleId}, {"simulations", QJsonArray{kind}},
            {"description", "Synthetic lesson"}, {"level", "Beginner"}, {"equipment", QJsonArray()},
            {"steps", QJsonArray{QJsonObject{{"action", "ignition"}, {"value", "on"}}, QJsonObject{{"action", "wait"}, {"ms", 100}}}}};
        writeAddonFile(directory, QStringLiteral("lessons/packaged.json"), QJsonDocument(lesson).toJson());
        lessons.append(QStringLiteral("lessons/packaged.json"));
    }
    const QJsonArray options = kind == QLatin1String("motorcycle") ? QJsonArray{"engine_obd"} : QJsonArray{"engine_obd", "tpms", "srs", "esc"};
    writeAddonManifest(directory, QJsonObject{{"schemaVersion", 1}, {"id", id}, {"name", "Test " + id}, {"version", "1.0.0"},
        {"publisher", "EcuDiagSim tests"}, {"license", "Test fixture"}, {"licenseFile", "LICENSE.txt"},
        {"vehicles", QJsonArray{QJsonObject{{"id", vehicleId}, {"name", "Test " + vehicleId}, {"simulation", kind},
            {"model", "model.glb"}, {"equipmentOptions", options}, {"defaultEquipment", QJsonArray()}, {"lessons", lessons}}}}});
    return directory;
}

/// A manual car and a motorcycle add-on, as the app tests use them.
inline void writeProfileAddonFixtures(const QString &root)
{
    writeAddonFixture(root, QStringLiteral("test-manual"), QStringLiteral("test-manual-car"), QStringLiteral("manual-car"),
        addonTestGlb(), true);
    writeAddonFixture(root, QStringLiteral("test-motorcycle"), QStringLiteral("test-motorcycle"), QStringLiteral("motorcycle"),
        addonTestGlb(), true);
}
