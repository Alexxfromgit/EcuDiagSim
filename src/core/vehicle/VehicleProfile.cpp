#include "vehicle/VehicleProfile.h"
#include "vehicle/ElectricalCircuit.h"

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <cmath>
#include <limits>

static void initializeProfileResources()
{
    Q_INIT_RESOURCE(ecusim_data);
}

namespace ecusim {
namespace {
bool text(const QJsonValue &v, qsizetype maximum = 2000)
{
    const QString s = v.toString();
    if (!v.isString() || s.trimmed().isEmpty())
        return false;
    // Count Unicode characters (code points), as the packager and the JSON schema do; a QString
    // stores characters outside the BMP as two UTF-16 units.
    qsizetype characters = 0;
    for (qsizetype i = 0; i < s.size(); ++i) {
        if (s.at(i).unicode() < 32 && s.at(i) != QLatin1Char('\n'))
            return false;
        if (!(s.at(i).isLowSurrogate() && i > 0 && s.at(i - 1).isHighSurrogate()))
            ++characters;
    }
    return characters <= maximum;
}

bool evidence(const QJsonObject &record, const QJsonObject &sources)
{
    static const QSet<QString> allowed{QStringLiteral("value"), QStringLiteral("status"),
        QStringLiteral("source"), QStringLiteral("locator"), QStringLiteral("note")};
    for (auto it = record.begin(); it != record.end(); ++it)
        if (!allowed.contains(it.key())) return false;
    const QString status = record.value(QStringLiteral("status")).toString();
    return record.contains(QStringLiteral("value"))
        && (status == QLatin1String("documented") || status == QLatin1String("derived") || status == QLatin1String("estimated"))
        && sources.contains(record.value(QStringLiteral("source")).toString())
        && text(record.value(QStringLiteral("locator"))) && text(record.value(QStringLiteral("note")));
}
} // namespace

std::shared_ptr<const VehicleProfile> VehicleProfile::parse(const QJsonObject &json, VehicleKind kind, QString *error)
{
    if (error) error->clear();
    auto fail = [&](const QString &reason) -> std::shared_ptr<const VehicleProfile> {
        if (error) *error = reason;
        return {};
    };
    static const bool initialized = [] { initializeProfileResources(); return true; }();
    Q_UNUSED(initialized);
    QFile rulesFile(QStringLiteral(":/ecusim/vehicle-profiles/parameter-rules.json"));
    if (!rulesFile.open(QIODevice::ReadOnly)) return fail(QStringLiteral("Missing profile parameter rules."));
    const auto rules = QJsonDocument::fromJson(rulesFile.readAll()).object();
    const auto profileVersion = json.value(QStringLiteral("profileVersion"));
    if ((profileVersion != QJsonValue(1) && profileVersion != QJsonValue(2))
        || json.value(QStringLiteral("simulation")).toString() != VehicleConfig::kindId(kind)
        || !text(json.value(QStringLiteral("summary"))))
        return fail(QStringLiteral("Profile version, simulation or summary is invalid."));
    const QSet<QString> top{QStringLiteral("profileVersion"), QStringLiteral("simulation"),
        QStringLiteral("summary"), QStringLiteral("sources"), QStringLiteral("parameters"), QStringLiteral("markers"),
        QStringLiteral("modelRotationDeg"), QStringLiteral("electrical")};
    for (auto it = json.begin(); it != json.end(); ++it)
        if (!top.contains(it.key())) return fail(QStringLiteral("Unknown profile field: ") + it.key());
    if (!json.value(QStringLiteral("sources")).isObject() || !json.value(QStringLiteral("parameters")).isObject()
        || !json.value(QStringLiteral("markers")).isObject()) return fail(QStringLiteral("Profile sections must be objects."));
    const auto sources = json.value(QStringLiteral("sources")).toObject();
    if (sources.isEmpty() || sources.size() > 64) return fail(QStringLiteral("Profile needs 1-64 sources."));
    // Anchored without "$", which would also accept a trailing newline.
    static const QRegularExpression id(QRegularExpression::anchoredPattern(QStringLiteral("[a-z0-9][a-z0-9_-]{0,63}")));
    for (auto it = sources.begin(); it != sources.end(); ++it) {
        const auto source = it.value().toObject();
        if (!id.match(it.key()).hasMatch() || source.size() != 2 || !text(source.value(QStringLiteral("title")))
            || !text(source.value(QStringLiteral("reference")))) return fail(QStringLiteral("Invalid profile source: ") + it.key());
    }
    auto result = std::make_shared<VehicleProfile>();
    result->simulation = kind;
    result->parameters = VehicleParameters::of(kind);
    result->document = json;
    // Names are kept identical to the shared numeric contract used by the packager.
#define FIELD(name) {QStringLiteral(#name), &VehicleParameters::name}
    const QHash<QString, double VehicleParameters::*> members{
        FIELD(massKg), FIELD(wheelRadiusM), FIELD(wheelbaseM), FIELD(trackM), FIELD(lengthM),
        FIELD(displacementL), FIELD(idleRpm), FIELD(redlineRpm), FIELD(ckpMaxRpm),
        FIELD(peakTorqueNm), FIELD(peakTorqueRpm), FIELD(torqueSpanRpm),
        FIELD(tankL), FIELD(startFuelL), FIELD(lowFuelL), FIELD(finalDrive), FIELD(reverseRatio)};
#undef FIELD
    const auto parameters = json.value(QStringLiteral("parameters")).toObject();
    for (auto it = parameters.begin(); it != parameters.end(); ++it) {
        const auto record = it.value().toObject();
        if (!evidence(record, sources)) return fail(QStringLiteral("Missing parameter evidence: ") + it.key());
        const auto value = record.value(QStringLiteral("value"));
        if (it.key() == QLatin1String("ratios")) {
            if (!value.isArray() || value.toArray().isEmpty() || value.toArray().size() > 6)
                return fail(QStringLiteral("Supply 1-6 forward ratios."));
            result->parameters.ratios.fill(0);
            result->parameters.gearCount = static_cast<int>(value.toArray().size());
            int gear = 1;
            double previous = std::numeric_limits<double>::infinity();
            for (const auto &ratio : value.toArray()) {
                if (!ratio.isDouble() || !std::isfinite(ratio.toDouble()) || ratio.toDouble() < .1
                    || ratio.toDouble() > 15 || ratio.toDouble() >= previous)
                    return fail(QStringLiteral("Forward ratios must be positive and strictly decreasing."));
                previous = ratio.toDouble();
                result->parameters.ratios[static_cast<size_t>(gear++)] = previous;
            }
        } else {
            const auto range = rules.value(it.key()).toArray();
            if (!members.contains(it.key()) || range.size() != 2 || !value.isDouble() || !std::isfinite(value.toDouble())
                || value.toDouble() < range.at(0).toDouble() || value.toDouble() > range.at(1).toDouble())
                return fail(QStringLiteral("Unknown or out-of-range parameter: ") + it.key());
            result->parameters.*members.value(it.key()) = value.toDouble();
        }
    }
    const auto &p = result->parameters;
    // The engine runs up to the rev limiter's overshoot, which the crank sensor must still measure.
    // Idle stays below the inherited idle-hold speed (and so below the overrun fuel cut-off);
    // otherwise a closed throttle at idle would brake the engine and cut its fuel.
    if (p.startFuelL > p.tankL || p.lowFuelL >= p.tankL || p.idleRpm >= p.redlineRpm
        || p.peakTorqueRpm >= p.redlineRpm || p.ckpMaxRpm < p.redlineRpm + kRevLimiterOvershootRpm
        || p.idleRpm >= p.idleHoldRpm || p.idleHoldRpm >= p.fuelCutRpm)
        return fail(QStringLiteral("Inconsistent fuel or engine parameter limits."));
    if (maxEngineAirGps(p) > kMaxProfileAirGps)
        return fail(QStringLiteral("Displacement and redline exceed the air flow the MAF sensor can report."));
    if (maxGearedSpeedKph(p) > kMaxProfileSpeedKph)
        return fail(QStringLiteral("The tallest gear (forward or reverse) at the rev limiter exceeds the speed the wheel sensors can report."));
    if (maxEngineFuelRateLph(p) > kMaxProfileFuelLph)
        return fail(QStringLiteral("Engine speed and torque exceed the fuel rate CAN can report."));
    if (json.contains(QStringLiteral("modelRotationDeg"))) {
        const auto rotation = json.value(QStringLiteral("modelRotationDeg")).toObject();
        const auto value = rotation.value(QStringLiteral("value"));
        if (!evidence(rotation, sources) || !value.isArray() || value.toArray().size() != 3)
            return fail(QStringLiteral("Invalid model rotation evidence."));
        for (const auto &angle : value.toArray())
            if (!angle.isDouble() || !std::isfinite(angle.toDouble()) || std::abs(angle.toDouble()) > 360)
                return fail(QStringLiteral("Model rotation must be three finite angles within +/-360 degrees."));
    }
    const auto markers = json.value(QStringLiteral("markers")).toObject();
    if (markers.size() > 128) return fail(QStringLiteral("At most 128 profile markers are supported."));
    for (auto it = markers.begin(); it != markers.end(); ++it) {
        const auto record = it.value().toObject();
        const auto value = record.value(QStringLiteral("value"));
        if (!id.match(it.key()).hasMatch() || !evidence(record, sources) || !value.isArray() || value.toArray().size() != 3)
            return fail(QStringLiteral("Invalid profile marker: ") + it.key());
        for (const auto &coordinate : value.toArray())
            if (!coordinate.isDouble() || !std::isfinite(coordinate.toDouble()) || std::abs(coordinate.toDouble()) > 20)
                return fail(QStringLiteral("Profile marker coordinates must be finite metres within +/-20."));
    }
    if (json.contains(QStringLiteral("electrical"))) {
        if (profileVersion != QJsonValue(2) || kind != VehicleKind::AutomaticCar || !json.value("electrical").isObject())
            return fail(QStringLiteral("Electrical circuits require profile version 2 and an automatic car."));
        if (!ElectricalCircuit::validate(json.value("electrical").toObject(),
                [&](const QJsonObject &record) { return evidence(record, sources); }, error)) return {};
        // A wired air flow meter replaces the generic, engine-sized one: its characteristic must
        // reach the engine's maximum air flow, or a healthy meter saturates and reads as faulty.
        const auto maf = json.value("electrical").toObject().value("sensors").toObject().value("maf").toObject()
                             .value("curve").toArray();
        if (!maf.isEmpty() && maf.last().toArray().at(0).toDouble() < maxEngineAirGps(p))
            return fail(QStringLiteral("The wired MAF characteristic ends below the engine's maximum air flow."));
    }
    return result;
}
} // namespace ecusim
