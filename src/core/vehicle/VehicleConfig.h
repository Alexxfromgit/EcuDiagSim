#pragma once

#include <QJsonArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>
#include <memory>

namespace ecusim {

struct VehicleParameters;
struct VehicleProfile;

/// The built-in simulation a vehicle uses. Vehicle identity (the original sedan, an add-on's
/// model) is separate: several vehicles can share one kind. The identifiers are the add-on
/// manifest's "simulation" values and a lesson's "simulations" list.
enum class VehicleKind { AutomaticCar, ManualCar, Motorcycle };

/// Optional systems that can be fitted to the virtual vehicle, like the equipment list of a
/// real car. The base car (engine, transmission, ABS, body, cluster) is always fitted.
enum class Equipment {
    EngineObd, ///< MAF, upstream O2 sensor with fuel trims, misfire detection
    Tpms,      ///< tyre pressure monitoring in the BCM
    Srs,       ///< airbag control module
    Esc,       ///< steering angle and yaw rate sensors, stability control in the ABS
};

/// What the Settings page shows for one catalog item.
struct EquipmentInfo
{
    Equipment item;
    QString id;          ///< stable identifier used in settings and lesson files, e.g. "tpms"
    QString name;
    QString description;
    QStringList adds;    ///< sensors, control units, lamps and DTC families it brings along
    bool implemented = false; ///< false: listed in the catalog, but not available yet
};

/// The equipment fitted to one Simulation. Fixed for the lifetime of a Simulation: fitting or
/// removing something means building a new vehicle, which keeps every run reproducible.
class VehicleConfig
{
public:
    VehicleConfig() = default;

    VehicleKind kind() const { return m_kind; }
    /// Selects the simulation kind and removes equipment the kind cannot carry.
    void setKind(VehicleKind kind);
    const VehicleParameters &parameters() const;
    std::shared_ptr<const VehicleProfile> profile() const { return m_profile; }
    void setProfile(std::shared_ptr<const VehicleProfile> profile);
    bool motorcycle() const { return m_kind == VehicleKind::Motorcycle; }
    /// Clutch and manual gearbox, no automatic transmission control unit.
    bool manual() const { return m_kind == VehicleKind::ManualCar || m_kind == VehicleKind::Motorcycle; }
    /// Whether this kind can carry the item (a motorcycle has no TPMS, airbags or ESC here).
    bool supports(Equipment item) const { return supports(m_kind, item); }
    static bool supports(VehicleKind kind, Equipment item);
    QString kindId() const { return kindId(m_kind); }
    static QString kindId(VehicleKind kind);      ///< "automatic-car", "manual-car", "motorcycle"
    static std::optional<VehicleKind> kindFromId(const QString &id);
    static QStringList kindIds();

    bool has(Equipment item) const { return (m_bits & bit(item)) != 0; }
    void fit(Equipment item, bool fitted = true);
    bool isEmpty() const { return m_bits == 0; }

    /// Identifiers of the fitted items, in catalog order.
    QStringList ids() const;
    /// Unknown identifiers and items that are not implemented yet are ignored.
    static VehicleConfig fromIds(const QStringList &ids);
    /// The "equipment" array of a lesson file.
    static VehicleConfig fromJson(const QJsonArray &ids);
    /// Everything fitted to either configuration.
    VehicleConfig united(const VehicleConfig &other) const;

    static const QList<EquipmentInfo> &catalog();
    static const EquipmentInfo *info(Equipment item);
    static std::optional<Equipment> fromId(const QString &id);

    friend bool operator==(const VehicleConfig &a, const VehicleConfig &b) { return a.m_bits == b.m_bits && a.m_kind == b.m_kind && a.m_profile == b.m_profile; }
    friend bool operator!=(const VehicleConfig &a, const VehicleConfig &b) { return !(a == b); }

private:
    static quint32 bit(Equipment item) { return 1u << static_cast<int>(item); }
    std::shared_ptr<const VehicleProfile> m_profile;
    quint32 m_bits = 0;
    VehicleKind m_kind = VehicleKind::AutomaticCar;
};

} // namespace ecusim
