#pragma once
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>

inline QByteArray addonTestGlb()
{
    QByteArray json = R"({"asset":{"version":"2.0"},"scenes":[{}],"scene":0})";
    while (json.size() % 4) json.append(' ');
    QByteArray bytes("glTF");
    auto append = [&](quint32 value) { char word[4]; qToLittleEndian(value, word); bytes.append(word, 4); };
    append(2); append(20 + static_cast<quint32>(json.size())); append(static_cast<quint32>(json.size())); append(0x4e4f534a);
    return bytes + json;
}

inline QString writeAddonFixture(const QString &root, const QString &id, const QString &vehicleId, const QString &kind,
    const QByteArray &model = addonTestGlb())
{
    const QString directory = QDir(root).filePath(id);
    QDir().mkpath(directory);
    QJsonArray files;
    auto add = [&](const QString &path, const QByteArray &bytes) {
        QFile file(QDir(directory).filePath(path));
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) qFatal("Cannot write add-on fixture");
        files.append(QJsonObject{{"path", path}, {"size", bytes.size()},
            {"sha256", QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())}});
    };
    add(QStringLiteral("model.glb"), model);
    add(QStringLiteral("LICENSE.txt"), QByteArray("Synthetic test data, no third-party vehicle assets.\n"));
    const QJsonArray options = kind == QLatin1String("motorcycle") ? QJsonArray{"engine_obd"} : QJsonArray{"engine_obd", "tpms", "srs", "esc"};
    QJsonObject manifest{{"schemaVersion", 1}, {"id", id}, {"name", "Test " + id}, {"version", "1.0.0"},
        {"minAppVersion", "0.4.0"}, {"publisher", "EcuDiagSim tests"}, {"license", "Test fixture"},
        {"licenseFile", "LICENSE.txt"}, {"files", files}, {"vehicles", QJsonArray{QJsonObject{
            {"id", vehicleId}, {"name", "Test " + vehicleId}, {"simulation", kind}, {"model", "model.glb"},
            {"equipmentOptions", options}, {"defaultEquipment", QJsonArray()}, {"lessons", QJsonArray()}}}}};
    QFile file(QDir(directory).filePath(QStringLiteral("addon.json")));
    if (!file.open(QIODevice::WriteOnly)) qFatal("Cannot write add-on manifest");
    file.write(QJsonDocument(manifest).toJson());
    return directory;
}

inline void writeProfileAddonFixtures(const QString &root)
{
    writeAddonFixture(root, QStringLiteral("test-civic"), QStringLiteral("civic"), QStringLiteral("manual-car"));
    writeAddonFixture(root, QStringLiteral("test-motorcycle"), QStringLiteral("cbr650r"), QStringLiteral("motorcycle"));
}
