#include "tester/Decode.h"

#include "diag/DtcCatalog.h"
#include "diag/DtcManager.h"
#include "diag/UdsDefs.h"

namespace ecusim {

namespace {
quint8 u8(const QByteArray &a, qsizetype i)
{
    return static_cast<quint8>(a.at(i));
}
quint32 u24(const QByteArray &a, qsizetype i)
{
    return (quint32{u8(a, i)} << 16) | (quint32{u8(a, i + 1)} << 8) | u8(a, i + 2);
}
} // namespace

const QList<DidInfo> &didCatalog()
{
    static const QList<DidInfo> catalog = {
        {0xF186, "Active diagnostic session", DidInfo::U8, 1, 1, 0, ""},
        {0xF187, "Spare part number", DidInfo::Ascii, 12, 1, 0, ""},
        {0xF18C, "ECU serial number", DidInfo::Ascii, 12, 1, 0, ""},
        {0xF190, "VIN", DidInfo::Ascii, 17, 1, 0, ""},
        {0xF195, "Software version", DidInfo::Ascii, 12, 1, 0, ""},
        // OBD PIDs mapped to DIDs 0xF4xx
        {0xF400, "Supported PIDs 01-20", DidInfo::Raw, 4, 1, 0, ""},
        {0xF401, "Monitor status", DidInfo::Raw, 4, 1, 0, ""},
        {0xF404, "Calculated engine load", DidInfo::U8, 1, 100.0 / 255.0, 0, "%"},
        {0xF405, "Engine coolant temperature", DidInfo::U8, 1, 1, -40, "°C"},
        {0xF40C, "Engine speed", DidInfo::U16, 2, 0.25, 0, "rpm"},
        {0xF40D, "Vehicle speed", DidInfo::U8, 1, 1, 0, "km/h"},
        {0xF406, "Short term fuel trim B1", DidInfo::U8, 1, 100.0 / 128.0, -100, "%"},
        {0xF407, "Long term fuel trim B1", DidInfo::U8, 1, 100.0 / 128.0, -100, "%"},
        {0xF410, "Mass air flow", DidInfo::U16, 2, 0.01, 0, "g/s"},
        {0xF411, "Throttle position", DidInfo::U8, 1, 100.0 / 255.0, 0, "%"},
        {0xF414, "O2 sensor B1S1 voltage", DidInfo::Raw, 2, 1, 0, ""},
        {0xF41F, "Run time since engine start", DidInfo::U16, 2, 1, 0, "s"},
        {0xF42F, "Fuel tank level input", DidInfo::U8, 1, 100.0 / 255.0, 0, "%"},
        {0xF40B, "Intake manifold absolute pressure", DidInfo::U8, 1, 1, 0, "kPa"},
        {0xF40F, "Intake air temperature", DidInfo::U8, 1, 1, -40, "°C"},
        {0xF449, "Accelerator pedal position D", DidInfo::U8, 1, 100.0 / 255.0, 0, "%"},
        {0xF44A, "Accelerator pedal position E", DidInfo::U8, 1, 100.0 / 255.0, 0, "%"},
        {0xF45E, "Engine fuel rate", DidInfo::U16, 2, 0.05, 0, "l/h"},
        {0xF420, "Supported PIDs 21-40", DidInfo::Raw, 4, 1, 0, ""},
        {0xF440, "Supported PIDs 41-60", DidInfo::Raw, 4, 1, 0, ""},
        {0xF442, "Control module voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        // all coded control units (ABS: flags + rolling circumference in mm, BCM: function bits)
        {0x0100, "Variant coding", DidInfo::Raw, 0, 1, 0, ""},
        // ECM
        {0x1001, "Coolant sensor voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1002, "Throttle sensor voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1003, "Engine state (bit0 running, bit1 limp, bit2 MIL)", DidInfo::U8, 1, 1, 0, ""},
        {0x1004, "Throttle adaptation (learned flag, closed position mV)", DidInfo::Raw, 3, 1, 0, ""},
        {0x1005, "Oil pressure", DidInfo::U8, 1, 0.05, 0, "bar"},
        {0x1010, "Misfires per cylinder 1-4 (last 200 revolutions)", DidInfo::Raw, 4, 1, 0, ""},
        {0x1020, "Manual gear (-1 R, 0 N, 1..6)", DidInfo::U8, 1, 1, -1, ""},
        {0x1021, "Clutch pulled", DidInfo::U8, 1, 1, 0, "%"},
        {0x1022, "Side stand down", DidInfo::U8, 1, 1, 0, ""},
        {0x1023, "Engine stop switch", DidInfo::U8, 1, 1, 0, ""},
        {0x1024, "Tip-over input", DidInfo::U8, 1, 1, 0, ""},
        {0x1025, "Starter interlock permitted", DidInfo::U8, 1, 1, 0, ""},
        {0x1011, "Air flow sensor voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1006, "Oil pressure sensor voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1007, "Fuel level sender voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1030, "Electrical load detector signal voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1031, "Alternator field monitor signal voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1032, "Alternator L signal voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1033, "Alternator C control voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1034, "Charge warning requested", DidInfo::U8, 1, 1, 0, ""},
        {0x1035, "Intake air temperature sensor voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1036, "MAP sensor voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1037, "Throttle position sensor B voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1038, "Pedal position sensor A voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1039, "Pedal position sensor B voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x103A, "Oil pressure switch input voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x103B, "Oil pressure switch (1 = closed, low pressure)", DidInfo::U8, 1, 1, 0, ""},
        {0x103C, "Coolant temperature sensor 2 voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x103D, "Crankshaft position sensor input average voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x103E, "Electronic throttle power input voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x103F, "Throttle actuator driver current", DidInfo::U16, 2, 0.001, 0, "A"},
        {0x1040, "Camshaft position sensor A input average voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1041, "Camshaft position sensor B input average voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1042, "Knock sensor input voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1043, "A/F sensor heater driver voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1044, "Secondary HO2S heater driver voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        {0x1045, "ETCS state (bit0 relay energised, bit1 shut down)", DidInfo::U8, 1, 1, 0, ""},
        {0x1046, "Ignition coil primary current (bit0..3 = cylinder 1..4)", DidInfo::U8, 1, 1, 0, ""},
        // TCM
        {0x2001, "Current gear", DidInfo::U8, 1, 1, 0, ""},
        {0x2002, "Transmission fluid temperature", DidInfo::U8, 1, 1, -40, "°C"},
        {0x2003, "Fluid temp. sensor voltage", DidInfo::U16, 2, 0.001, 0, "V"},
        // ABS
        {0x3001, "Wheel speed FL", DidInfo::U16, 2, 0.01, 0, "km/h"},
        {0x3002, "Wheel speed FR", DidInfo::U16, 2, 0.01, 0, "km/h"},
        {0x3003, "Wheel speed RL", DidInfo::U16, 2, 0.01, 0, "km/h"},
        {0x3004, "Wheel speed RR", DidInfo::U16, 2, 0.01, 0, "km/h"},
        {0x3005, "Brake pressure", DidInfo::U8, 1, 1, 0, "bar"},
        {0x3010, "ABS warning lamp output", DidInfo::U8, 1, 1, 0, ""},
        {0x3020, "Steering angle (calibrated)", DidInfo::U16, 2, 0.1, -3276.8, "deg"},
        {0x3021, "Yaw rate", DidInfo::U16, 2, 0.01, -327.68, "deg/s"},
        {0x3022, "Steering angle sensor calibrated", DidInfo::U8, 1, 1, 0, ""},
        // BCM
        {0x4001, "Battery voltage", DidInfo::U8, 1, 0.1, 0, "V"},
        {0x4002, "Exterior lamps (bit0 low, bit1 high, bit2 park, bit3 left, bit4 right)", DidInfo::U8, 1, 1, 0, ""},
        {0x4003, "Doors (bit0-3 ajar FL/FR/RL/RR, bit7 locked)", DidInfo::U8, 1, 1, 0, ""},
        {0x4010, "Low beam output", DidInfo::U8, 1, 1, 0, ""},
        {0x4011, "Door lock output", DidInfo::U8, 1, 1, 0, ""},
        {0x4004, "Switch inputs (bit0 park brake)", DidInfo::U8, 1, 1, 0, ""},
        {0x5001, "Driver squib resistance", DidInfo::U16, 2, 0.01, 0, "ohm"},
        {0x5002, "Passenger squib resistance", DidInfo::U16, 2, 0.01, 0, "ohm"},
        {0x5003, "Belt switch (bit0 buckled, bit1 circuit open)", DidInfo::U8, 1, 1, 0, ""},
        {0x5010, "Crash record (stored, delta-v km/h, driver belted)", DidInfo::Raw, 3, 1, 0, ""},
        {0x4020, "Tyre pressure FL", DidInfo::U8, 1, 0.02, 0, "bar"},
        {0x4021, "Tyre pressure FR", DidInfo::U8, 1, 0.02, 0, "bar"},
        {0x4022, "Tyre pressure RL", DidInfo::U8, 1, 0.02, 0, "bar"},
        {0x4023, "Tyre pressure RR", DidInfo::U8, 1, 0.02, 0, "bar"},
        {0x4024, "Tyre temperatures FL FR RL RR (+40 degC)", DidInfo::Raw, 4, 1, 0, ""},
        {0x0310, "TPMS sensor ID FL", DidInfo::Raw, 4, 1, 0, ""},
        {0x0311, "TPMS sensor ID FR", DidInfo::Raw, 4, 1, 0, ""},
        {0x0312, "TPMS sensor ID RL", DidInfo::Raw, 4, 1, 0, ""},
        {0x0313, "TPMS sensor ID RR", DidInfo::Raw, 4, 1, 0, ""},
        {0x0314, "TPMS IDs received but not learned (count, IDs)", DidInfo::Raw, 0, 1, 0, ""},
    };
    return catalog;
}

const DidInfo *didInfo(quint16 did)
{
    for (const DidInfo &d : didCatalog())
        if (d.did == did)
            return &d;
    return nullptr;
}

DecodedValue decodeDid(quint16 did, const QByteArray &data)
{
    DecodedValue v;
    v.did = did;
    const DidInfo *info = didInfo(did);
    if (!info) {
        v.name = QStringLiteral("DID 0x%1").arg(did, 4, 16, QLatin1Char('0')).toUpper();
        v.value = toHex(data);
        return v;
    }
    v.name = QString::fromUtf8(info->name);
    v.unit = QString::fromUtf8(info->unit);

    if ((did == 0x5001 || did == 0x5002) && data.size() >= 2 && u8(data, 0) == 0xFF && u8(data, 1) == 0xFF) {
        v.value = QStringLiteral("open circuit");
        v.unit.clear();
        return v;
    }
    if (did == 0xF414 && data.size() >= 2) {
        // PID 14: A = sensor voltage (0.005 V), B = short term trim it drives, FF = not used for trim.
        v.number = u8(data, 0) * 0.005;
        v.value = QString::number(v.number, 'f', 3) + QStringLiteral(" V, ")
            + (u8(data, 1) == 0xFF ? QStringLiteral("open loop")
                                   : QStringLiteral("trim %1 %").arg((u8(data, 1) - 128) * 100.0 / 128.0, 0, 'f', 1));
        return v;
    }
    if (did == 0xF401 && data.size() >= 1) {
        const quint8 a = u8(data, 0);
        v.number = a & 0x7F;
        v.value = QStringLiteral("MIL %1, %2 confirmed DTC(s)").arg(QLatin1String(a & 0x80 ? "ON" : "off")).arg(a & 0x7F);
        return v;
    }
    switch (info->kind) {
    case DidInfo::U8:
    case DidInfo::U16: {
        const int need = info->kind == DidInfo::U8 ? 1 : 2;
        if (data.size() < need) {
            v.value = toHex(data);
            break;
        }
        const double raw = need == 1 ? u8(data, 0) : (u8(data, 0) << 8) | u8(data, 1);
        v.number = raw * info->factor + info->offset;
        const bool integral = info->factor == 1.0;
        v.value = QString::number(v.number, 'f', integral ? 0 : (info->factor < 0.1 ? 2 : 1));
        break;
    }
    case DidInfo::Ascii:
        v.value = QString::fromLatin1(data).trimmed();
        break;
    case DidInfo::Raw:
        v.value = toHex(data);
        break;
    }
    return v;
}

QList<DtcInfo> parseUdsDtcList(const QByteArray &response)
{
    QList<DtcInfo> list;
    if (response.size() < 3 || u8(response, 0) != 0x59)
        return list;
    for (qsizetype i = 3; i + 3 < response.size(); i += 4) {
        DtcInfo d;
        d.code = u24(response, i);
        d.status = u8(response, i + 3);
        d.text = dtcDescription(d.code);
        list.append(d);
    }
    return list;
}

QList<DtcInfo> parseObdDtcList(const QByteArray &response)
{
    QList<DtcInfo> list;
    if (response.size() < 2)
        return list;
    const quint8 sid = u8(response, 0);
    if (sid != 0x43 && sid != 0x47)
        return list;
    const int count = u8(response, 1);
    for (qsizetype i = 2; i + 1 < response.size() && list.size() < count; i += 2) {
        DtcInfo d;
        d.code = ((quint32{u8(response, i)} << 8) | u8(response, i + 1)) << 8;
        d.status = sid == 0x43 ? DtcStatus::Confirmed : DtcStatus::Pending;
        d.text = dtcDescription(d.code);
        list.append(d);
    }
    return list;
}

QList<DecodedValue> parseSnapshot(const QByteArray &response)
{
    QList<DecodedValue> values;
    // 59 04 DTC(3) status [record count (DID(2) data)*]
    if (response.size() < 8 || u8(response, 0) != 0x59 || u8(response, 1) != 0x04)
        return values;
    const int count = u8(response, 7);
    qsizetype pos = 8;
    for (int n = 0; n < count && pos + 2 <= response.size(); ++n) {
        const quint16 did = static_cast<quint16>((u8(response, pos) << 8) | u8(response, pos + 1));
        pos += 2;
        const DidInfo *info = didInfo(did);
        if (!info)
            break; // unknown length: cannot continue parsing
        values.append(decodeDid(did, response.mid(pos, info->length)));
        pos += info->length;
    }
    return values;
}

QList<DecodedValue> parseDataResponse(const QByteArray &response)
{
    QList<DecodedValue> values;
    if (response.isEmpty())
        return values;
    const quint8 sid = u8(response, 0);
    qsizetype pos = 1;
    if (sid == 0x62) {
        while (pos + 2 <= response.size()) {
            const quint16 did = static_cast<quint16>((u8(response, pos) << 8) | u8(response, pos + 1));
            pos += 2;
            const DidInfo *info = didInfo(did);
            const qsizetype len = info && info->length > 0 ? info->length : response.size() - pos;
            values.append(decodeDid(did, response.mid(pos, len)));
            pos += len;
        }
    } else if (sid == 0x41) {
        while (pos < response.size()) {
            const quint16 did = static_cast<quint16>(0xF400 | u8(response, pos));
            pos += 1;
            const DidInfo *info = didInfo(did);
            const qsizetype len = info ? info->length : response.size() - pos;
            values.append(decodeDid(did, response.mid(pos, len)));
            pos += len;
        }
    }
    return values;
}

QString routineStatusText(quint8 status)
{
    switch (status) {
    case 0x01: return QStringLiteral("running");
    case 0x02: return QStringLiteral("completed successfully");
    case 0x03: return QStringLiteral("aborted");
    case 0x04: return QStringLiteral("failed");
    default: return QStringLiteral("status 0x%1").arg(status, 2, 16, QLatin1Char('0'));
    }
}

QString explainResponse(const QByteArray &request, const QByteArray &response)
{
    if (response.isEmpty())
        return QStringLiteral("no response");
    const quint8 sid = u8(response, 0);
    if (sid == 0x7F && response.size() >= 3) {
        return QStringLiteral("negative response to %1: %2 (0x%3)")
            .arg(serviceName(u8(response, 1)), nrcName(u8(response, 2)))
            .arg(u8(response, 2), 2, 16, QLatin1Char('0'));
    }
    const quint8 reqSid = static_cast<quint8>(sid - 0x40);
    QString text = QStringLiteral("positive response to %1").arg(serviceName(reqSid));

    switch (reqSid) {
    case Sid::DiagnosticSessionControl:
        if (response.size() >= 2)
            text += u8(response, 1) == 0x03 ? QStringLiteral(": extended session active")
                                            : QStringLiteral(": default session active");
        break;
    case Sid::ReadDtcInformation:
        if (response.size() >= 2 && (u8(response, 1) == 0x02 || u8(response, 1) == 0x0A))
            text += QStringLiteral(": %1 DTC(s)").arg(parseUdsDtcList(response).size());
        else if (response.size() >= 6 && u8(response, 1) == 0x01)
            text += QStringLiteral(": count = %1").arg((u8(response, 4) << 8) | u8(response, 5));
        else if (response.size() >= 6 && (u8(response, 1) == 0x04 || u8(response, 1) == 0x06))
            text += QStringLiteral(": %1").arg(dtcToString(u24(response, 2)));
        break;
    case Sid::ObdStoredDtcs:
    case Sid::ObdPendingDtcs:
        text += QStringLiteral(": %1 DTC(s)").arg(parseObdDtcList(response).size());
        break;
    case Sid::SecurityAccess:
        if (response.size() >= 2)
            text += u8(response, 1) == 0x01 ? QStringLiteral(": seed received") : QStringLiteral(": ECU unlocked");
        break;
    case Sid::WriteDataByIdentifier:
        if (response.size() >= 3)
            text += QStringLiteral(": DID 0x%1 written").arg((u8(response, 1) << 8) | u8(response, 2), 4, 16, QLatin1Char('0'));
        break;
    case Sid::RoutineControl:
        if (response.size() >= 4) {
            static const char *kTypes[] = {"", "started", "stopped", "results"};
            const quint8 type = u8(response, 1);
            text += QStringLiteral(": routine 0x%1 %2")
                        .arg((u8(response, 2) << 8) | u8(response, 3), 4, 16, QLatin1Char('0'))
                        .arg(QLatin1String(type <= 3 ? kTypes[type] : "?"));
            if (response.size() >= 5)
                text += QStringLiteral(", %1").arg(routineStatusText(u8(response, 4)));
        }
        break;
    case Sid::ReadDataByIdentifier:
    case Sid::ObdCurrentData: {
        QStringList parts;
        for (const DecodedValue &v : parseDataResponse(response))
            parts << QStringLiteral("%1 = %2%3").arg(v.name, v.value, v.unit.isEmpty() ? QString() : QLatin1Char(' ') + v.unit);
        if (!parts.isEmpty())
            text += QStringLiteral(": ") + parts.join(QStringLiteral("; "));
        break;
    }
    default:
        break;
    }
    Q_UNUSED(request);
    return text;
}

} // namespace ecusim
