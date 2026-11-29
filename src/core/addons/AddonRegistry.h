#pragma once

#include "vehicle/VehicleConfig.h"

#include <QFileSystemWatcher>
#include <QMap>
#include <QObject>
#include <QTimer>

namespace ecusim {

struct AddonVehicle
{
    QString id, name, description, addonId, modelPath, revision;
    VehicleProfile simulation = VehicleProfile::Sedan;
    QStringList equipmentOptions, defaultEquipment, lessons;
};

struct InstalledAddon
{
    QString id, name, version, publisher, description, license, directory, error, revision;
    QList<AddonVehicle> vehicles;
    bool valid() const { return error.isEmpty(); }
};

/// Discovers data-only packages installed separately from the application. No package code is
/// loaded or executed. A package is available only after its complete manifest and files pass
/// validation. Installers publish a finished directory by rename, never by incremental copying.
class AddonRegistry : public QObject
{
    Q_OBJECT
public:
    explicit AddonRegistry(QString directory, QString appVersion, QObject *parent = nullptr);
    static QString defaultDirectory();
    static bool validId(const QString &id);
    static QString simulationId(VehicleProfile profile);
    QString directory() const { return m_directory; }
    const QList<InstalledAddon> &addons() const { return m_addons; }
    const AddonVehicle *vehicle(const QString &id) const;
    int installedCount() const;
    void rescan();
    /// Removes a discovered package only within this registry's root. Returns a user-facing error.
    QString uninstall(const QString &id);

signals:
    void changed();

private:
    InstalledAddon readAddon(const QString &directory) const;
    QString inventory() const;
    QString m_directory, m_appVersion;
    QList<InstalledAddon> m_addons;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
    QTimer m_poll;
    QString m_inventory;
};

} // namespace ecusim
