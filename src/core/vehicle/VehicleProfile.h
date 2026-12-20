#pragma once

#include "vehicle/VehicleParameters.h"

#include <QJsonObject>
#include <memory>

namespace ecusim {

/// Immutable, validated data from a schema-2 add-on. Unspecified parameters retain the
/// simulation's training defaults. Evidence records describe overrides, not OEM certification.
struct VehicleProfile
{
    VehicleKind simulation = VehicleKind::AutomaticCar;
    VehicleParameters parameters = kCarParameters;
    QJsonObject document;

    static std::shared_ptr<const VehicleProfile> parse(const QJsonObject &json, VehicleKind kind, QString *error);
};

} // namespace ecusim
