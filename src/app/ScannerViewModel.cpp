#include "ScannerViewModel.h"

#include "AppController.h"
#include "diag/DtcCatalog.h"
#include "diag/DtcManager.h"
#include "tester/Decode.h"

#include <algorithm>
#include <memory>

using namespace ecusim;

namespace {
constexpr int kMaxLog = 400;

QByteArray hex(const char *text)
{
    return fromHex(QString::fromLatin1(text));
}

/// Text for a code: the vehicle profile's own title for a manufacturer-specific code it assigns,
/// otherwise the built-in catalog worded for the vehicle kind.
QString describeDtc(const Simulation &sim, quint32 code)
{
    const QString title = sim.electrical().dtcTitle(code);
    return title.isEmpty() ? dtcDescription(code, sim.config().kind()) : title;
}

QVariantMap dtcRow(const DtcInfo &d, const QString &ecu, bool obd, const Simulation &sim)
{
    const quint8 ftb = d.code & 0xFF;
    QVariantMap m;
    m[QStringLiteral("ecu")] = ecu;
    m[QStringLiteral("code")] = dtcToString(d.code, false);
    m[QStringLiteral("fullCode")] = dtcToString(d.code, true);
    m[QStringLiteral("ftb")] = obd ? QString() : QStringLiteral("%1").arg(ftb, 2, 16, QLatin1Char('0')).toUpper();
    m[QStringLiteral("ftbText")] = obd ? QString() : failureTypeText(ftb);
    const QString text = describeDtc(sim, d.code);
    m[QStringLiteral("text")] = !text.isEmpty() ? text : d.text.isEmpty() ? QStringLiteral("(unknown DTC)") : d.text;
    m[QStringLiteral("status")] = d.status;
    m[QStringLiteral("statusHex")] = QStringLiteral("0x") + QStringLiteral("%1").arg(d.status, 2, 16, QLatin1Char('0')).toUpper();
    m[QStringLiteral("statusNames")] = dtcStatusNames(d.status);
    m[QStringLiteral("confirmed")] = bool(d.status & DtcStatus::Confirmed);
    m[QStringLiteral("pending")] = bool(d.status & DtcStatus::Pending);
    m[QStringLiteral("active")] = bool(d.status & DtcStatus::TestFailed);
    m[QStringLiteral("lamp")] = bool(d.status & DtcStatus::WarningIndicatorRequested);
    m[QStringLiteral("obd")] = obd;
    return m;
}

/// Live data identifiers per ECU for the "read data" button.
QList<quint16> liveDids(int target)
{
    switch (target) {
    case 0: return {0xF40C, 0xF40D, 0xF405, 0xF411, 0xF404, 0xF442, 0xF42F, 0x1001, 0x1002, 0x1003,
        0xF406, 0xF407, 0xF410, 0xF414, 0x1010}; // the last ones only with the engine OBD pack
    case 1: return {0x2001, 0x2002, 0x2003, 0xF40D, 0xF442};
    case 2: return {0x3001, 0x3002, 0x3003, 0x3004, 0x3005, 0xF40D, 0xF442, 0x3020, 0x3021, 0x3022}; // last: ESC only
    case 4: return {0x5001, 0x5002, 0x5003, 0x5010}; // airbag module
    default: return {0x4001, 0x4002, 0x4003, 0x4004, 0xF442, 0x4020, 0x4021, 0x4022, 0x4023}; // tyres: TPMS only
    }
}
} // namespace

ScannerViewModel::ScannerViewModel(AppController *app)
    : QObject(app)
    , m_app(app)
{
}

DiagnosticTester &ScannerViewModel::tester() const
{
    return m_app->sim().tester();
}

QStringList ScannerViewModel::ecuNames() const
{
    // Every control unit with a diagnostic address, in address order: index = address - 0x7E0.
    QStringList names;
    for (Ecu *e : m_app->sim().ecus()) {
        const quint32 id = e->identity().requestId;
        if (id < DiagId::EcmRequest || id >= DiagId::EcmRequest + kMaxTargets)
            continue;
        const int index = static_cast<int>(id - DiagId::EcmRequest);
        while (names.size() <= index)
            names.append(QString());
        names[index] = QStringLiteral("%1  (0x%2)").arg(e->identity().name).arg(id, 3, 16).toUpper().replace(QLatin1String("0X"), QLatin1String("0x"));
    }
    return names;
}

void ScannerViewModel::setTarget(int target)
{
    target = qBound(0, target, static_cast<int>(ecuNames().size()) - 1);
    if (ecuNames().value(target).isEmpty()) return;
    if (target == m_target)
        return;
    m_target = target;
    emit targetChanged();
    emit stateChanged();
}

QVariantList ScannerViewModel::ioControls() const
{
    auto item = [](int did, const QString &name) {
        return QVariantMap{{QStringLiteral("did"), did}, {QStringLiteral("name"), name}};
    };
    switch (m_target) {
    case 2: return {item(0x3010, QStringLiteral("ABS warning lamp"))};
    case 3: return m_app->motorcycle() ? QVariantList{item(0x4010, QStringLiteral("Headlamp"))} : QVariantList{item(0x4010, QStringLiteral("Low beam")), item(0x4011, QStringLiteral("Door lock"))};
    default: return {};
    }
}

QVariantList ScannerViewModel::codings() const
{
    auto item = [](int did, const QString &name, const QString &hint, const QString &example) {
        return QVariantMap{{QStringLiteral("did"), did}, {QStringLiteral("name"), name},
            {QStringLiteral("hint"), hint}, {QStringLiteral("example"), example}};
    };
    switch (m_target) {
    case 2: {
        // With ESC fitted the factory flags are 01: an example of 00 would code the ESC out.
        // Likewise the example circumference is that of the fitted tyres (a profile may differ).
        const bool esc = m_app->sim().abs().escFitted();
        const int mm = m_app->sim().abs().factoryCircumferenceMm();
        const QString circumference = QStringLiteral("%1 %2").arg(mm >> 8, 2, 16, QLatin1Char('0'))
                                          .arg(mm & 0xFF, 2, 16, QLatin1Char('0')).toUpper();
        return {item(0x0100, QStringLiteral("Variant coding"),
            QStringLiteral("3 bytes: flags (bit0 stability control%1), rolling circumference in mm, e.g. %2 = %3 mm")
                .arg(esc ? QStringLiteral(", fitted: keep it set") : QStringLiteral(", not fitted: 00"), circumference)
                .arg(mm),
            (esc ? QStringLiteral("01 ") : QStringLiteral("00 ")) + circumference)};
    }
    case 4:
        return {item(0x0100, QStringLiteral("Variant coding"),
            QStringLiteral("1 byte: bit0 passenger airbag fitted, bit1 seat belt reminder"), QStringLiteral("03"))};
    case 3: {
        if (m_app->motorcycle()) return {};
        const bool tpms = m_app->sim().bcm().tpmsFitted();
        return {item(0x0100, QStringLiteral("Variant coding"),
            QStringLiteral("1 byte: bit0 lamp monitoring, bit1 auto-lock above 15 km/h, bit2 daytime running lights")
                + (tpms ? QStringLiteral(", bit3 tyre pressure monitoring") : QString()),
            tpms ? QStringLiteral("09") : QStringLiteral("01"))};
    }
    default: return {};
    }
}

QVariantList ScannerViewModel::routines() const
{
    auto item = [](int id, const QString &name, const QString &hint) {
        return QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("name"), name}, {QStringLiteral("hint"), hint}};
    };
    switch (m_target) {
    case 0: {
        QVariantList list{item(Ecm::kThrottleAdaptation, QStringLiteral("Throttle adaptation"),
            QStringLiteral("Ignition on, engine off, foot off the pedal, car at rest. Takes 3 s."))};
        if (m_app->sim().ecm().hasObdPack())
            list.append(item(Ecm::kResetFuelTrims, QStringLiteral("Reset fuel trims"),
                QStringLiteral("Forgets the learned long-term fuel trim, e.g. after fixing a vacuum leak.")));
        return list;
    }
    case 2:
        if (m_app->sim().abs().escFitted())
            return {item(AbsEcu::kSasCalibration, QStringLiteral("Steering angle calibration"),
                QStringLiteral("Wheels straight, car at rest, extended session + unlock: learns straight ahead."))};
        return {};
    case 3:
        if (m_app->sim().bcm().tpmsFitted())
            return {item(Bcm::kTpmsRelearn, QStringLiteral("TPMS sensor relearn"),
                QStringLiteral("Ignition on, car at rest: learns the ID of every wheel's sensor (max. 30 s)."))};
        return {};
    default: return {};
    }
}

QString ScannerViewModel::sessionText() const
{
    return m_session[m_target] == 3 ? QStringLiteral("Extended session") : QStringLiteral("Default session");
}

bool ScannerViewModel::keepAlive() const
{
    return tester().keepAlive(targetId());
}

void ScannerViewModel::setKeepAlive(bool on)
{
    tester().setKeepAlive(targetId(), on);
    emit stateChanged();
}

void ScannerViewModel::setPollMode(int mode)
{
    if (mode == m_pollMode)
        return;
    m_pollMode = mode;
    emit pollModeChanged();
}

void ScannerViewModel::simulationReset()
{
    std::fill(std::begin(m_session), std::end(m_session), 1);
    std::fill(std::begin(m_unlocked), std::end(m_unlocked), false);
    std::fill(std::begin(m_lastRequestMs), std::end(m_lastRequestMs), 0);
    if (m_target >= ecuNames().size() || ecuNames().value(m_target).isEmpty())
        m_target = 0; // the new vehicle has fewer control units
    m_background = false;
    setDtcs({}, {});
    setValues({}, {});
    emit stateChanged();
    emit targetChanged(); // a new vehicle may have other equipment: other routines and codings
}

void ScannerViewModel::addLog(const QString &kind, const QString &text)
{
    m_log.append(QVariantMap{{QStringLiteral("kind"), kind},
        {QStringLiteral("time"), QString::number(static_cast<double>(m_app->sim().nowMs()) / 1000.0, 'f', 3)},
        {QStringLiteral("text"), text}});
    while (m_log.size() > kMaxLog)
        m_log.removeFirst();
    emit logChanged();
}

void ScannerViewModel::clearLog()
{
    m_log.clear();
    emit logChanged();
}

void ScannerViewModel::setDtcs(const QString &title, const QVariantList &list)
{
    m_dtcTitle = title;
    m_dtcs = list;
    emit dtcsChanged();
}

void ScannerViewModel::setValues(const QString &title, const QVariantList &list)
{
    m_valuesTitle = title;
    m_values = list;
    emit valuesChanged();
}

QVariantMap ScannerViewModel::valueRow(const QString &ecu, const QString &name, const QString &value,
    const QString &unit)
{
    return {{QStringLiteral("ecu"), ecu}, {QStringLiteral("name"), name}, {QStringLiteral("value"), value},
        {QStringLiteral("unit"), unit}};
}

void ScannerViewModel::send(quint32 id, const QByteArray &request, DiagnosticTester::Callback callback)
{
    tester().request(id, request, std::move(callback), true, m_background);
}

void ScannerViewModel::resetTargetState(int index)
{
    if (m_session[index] == 1 && !m_unlocked[index])
        return;
    m_session[index] = 1;
    m_unlocked[index] = false;
    emit stateChanged();
}

void ScannerViewModel::updateSessionState()
{
    const qint64 now = m_app->sim().nowMs();
    for (Ecu *e : m_app->sim().ecus()) {
        const quint32 id = e->identity().requestId;
        if (id < DiagId::EcmRequest || id >= DiagId::EcmRequest + kMaxTargets)
            continue;
        const auto i = static_cast<int>(id - DiagId::EcmRequest);
        const bool kept = tester().keepAlive(id);
        if (!e->awake())
            resetTargetState(i); // power cycle: back to the default session, locked
        else if (m_session[i] != 1 && !kept && now - m_lastRequestMs[i] > DiagnosticServer::kS3TimeoutMs)
            resetTargetState(i); // S3 timeout
    }
}

/// Every finished exchange passes through here: log it and track session/security state.
void ScannerViewModel::onResult(const DiagResult &result)
{
    if (!result.responseExpected)
        return; // TesterPresent without response
    const int target = static_cast<int>(result.requestId) - 0x7E0;
    if (target >= 0 && target < kMaxTargets)
        m_lastRequestMs[target] = m_app->sim().nowMs(); // any request restarts the ECU's S3 timer
    // Polling traffic is not written to the log.
    const bool quiet = result.background;
    if (!quiet) {
        addLog(QStringLiteral("tx"),
            QStringLiteral("%1  %2   %3")
                .arg(QString::number(result.requestId, 16).toUpper(), toHex(result.request),
                    serviceName(static_cast<quint8>(result.request.at(0)))));
        if (result.responses.isEmpty()) {
            addLog(QStringLiteral("error"),
                result.transportError.isEmpty()
                    ? QStringLiteral("No response (P2 timeout). Ignition on? ECU powered and on the bus?")
                    : QStringLiteral("Transport error: ") + result.transportError);
        }
    }
    for (const DiagResponse &r : result.responses) {
        if (!quiet) {
            addLog(r.isNegative() ? QStringLiteral("neg") : QStringLiteral("rx"),
                QStringLiteral("%1  %2").arg(QString::number(r.canId, 16).toUpper(), toHex(r.data)));
            addLog(QStringLiteral("info"), QStringLiteral("%1: %2").arg(r.ecu, explainResponse(result.request, r.data)));
        }
        const int index = static_cast<int>(r.canId) - 0x7E8;
        if (index < 0 || index >= kMaxTargets || r.data.isEmpty())
            continue;
        if (r.isNegative()) {
            // The ECU says it is not in a session that allows this, or not unlocked.
            const quint8 nrc = r.nrc();
            if (nrc == Nrc::ServiceNotSupportedInActiveSession || nrc == Nrc::SubFunctionNotSupportedInActiveSession)
                resetTargetState(index);
            else if (nrc == Nrc::SecurityAccessDenied && m_unlocked[index]) {
                m_unlocked[index] = false;
                emit stateChanged();
            }
            continue;
        }
        const quint8 sid = static_cast<quint8>(r.data[0]);
        if (sid == 0x50 && r.data.size() >= 2) {
            m_session[index] = static_cast<quint8>(r.data[1]);
            m_unlocked[index] = false;
        } else if (sid == 0x67 && r.data.size() >= 2 && static_cast<quint8>(r.data[1]) == 0x02) {
            m_unlocked[index] = true;
        } else if (sid == 0x51) {
            m_session[index] = 1;
            m_unlocked[index] = false;
        } else if (sid == 0x62 && r.data.size() == 4 && static_cast<quint8>(r.data[1]) == 0xF1
            && static_cast<quint8>(r.data[2]) == 0x86) {
            // Active session DID: lets us notice an S3 timeout.
            if (m_session[index] != static_cast<quint8>(r.data[3])) {
                m_session[index] = static_cast<quint8>(r.data[3]);
                m_unlocked[index] = false;
            }
        }
    }
    emit stateChanged();
}

// --- OBD-II -----------------------------------------------------------------

// Functions that need several requests collect their rows in a buffer owned by that one
// operation, so a second click or a poll running at the same time cannot mix into it.
using Rows = std::shared_ptr<QVariantList>;

void ScannerViewModel::obdLiveData()
{
    const Rows rows = std::make_shared<QVariantList>();
    auto collect = [rows](const DiagResult &r) {
        for (const DiagResponse &rsp : r.responses)
            for (const DecodedValue &v : parseDataResponse(rsp.data))
                rows->append(valueRow(rsp.ecu, v.name, v.value, v.unit));
    };
    send(DiagId::Functional, hex("01 01 04 05 0C 0D 11"), collect);
    if (m_app->sim().ecm().hasObdPack())
        send(DiagId::Functional, hex("01 06 07 10 14"), collect);
    send(DiagId::Functional, hex("01 1F 2F 42 5E"), [this, rows, collect](const DiagResult &r) {
        collect(r);
        setValues(QStringLiteral("OBD-II live data (Mode 01)"), *rows);
    });
}

void ScannerViewModel::obdReadCodes()
{
    const Rows rows = std::make_shared<QVariantList>();
    send(DiagId::Functional, hex("03"), [this, rows](const DiagResult &r) {
        for (const DiagResponse &rsp : r.responses)
            for (const DtcInfo &d : parseObdDtcList(rsp.data))
                rows->append(dtcRow(d, rsp.ecu, true, m_app->sim()));
    });
    send(DiagId::Functional, hex("07"), [this, rows](const DiagResult &r) {
        for (const DiagResponse &rsp : r.responses) {
            for (const DtcInfo &d : parseObdDtcList(rsp.data)) {
                // A confirmed DTC is usually pending as well; list it once.
                bool known = false;
                for (qsizetype i = 0; i < rows->size(); ++i) {
                    QVariantMap row = rows->at(i).toMap();
                    if (row.value(QStringLiteral("code")) == dtcToString(d.code, false)
                        && row.value(QStringLiteral("ecu")) == rsp.ecu) {
                        row[QStringLiteral("pending")] = true;
                        (*rows)[i] = row;
                        known = true;
                    }
                }
                if (!known)
                    rows->append(dtcRow(d, rsp.ecu, true, m_app->sim()));
            }
        }
        setDtcs(QStringLiteral("OBD-II: stored (Mode 03) and pending (Mode 07) codes"), *rows);
    });
}

void ScannerViewModel::obdClearCodes()
{
    send(DiagId::Functional, hex("04"), [this](const DiagResult &) { obdReadCodes(); });
}

void ScannerViewModel::obdFreezeFrame()
{
    const Rows rows = std::make_shared<QVariantList>();
    send(DiagId::Functional, hex("02 02 00"), [this, rows](const DiagResult &r) {
        for (const DiagResponse &rsp : r.responses) {
            if (rsp.data.size() < 5)
                continue;
            const quint32 code = ((quint32{static_cast<quint8>(rsp.data[3])} << 8) | static_cast<quint8>(rsp.data[4])) << 8;
            rows->append(valueRow(rsp.ecu, QStringLiteral("DTC that stored the freeze frame"),
                code ? dtcToString(code, false) + QStringLiteral("  ") + describeDtc(m_app->sim(), code)
                     : QStringLiteral("none"),
                {}));
        }
    });
    static const quint8 kPids[] = {0x04, 0x05, 0x0C, 0x0D, 0x11, 0x42};
    for (quint8 pid : kPids) {
        QByteArray request = hex("02 00 00");
        request[1] = static_cast<char>(pid);
        const bool last = pid == 0x42;
        send(DiagId::Functional, request, [this, rows, pid, last](const DiagResult &r) {
            for (const DiagResponse &rsp : r.responses) {
                if (rsp.data.size() < 4)
                    continue;
                const DecodedValue v = decodeDid(static_cast<quint16>(0xF400 | pid), rsp.data.mid(3));
                rows->append(valueRow(rsp.ecu, v.name, v.value, v.unit));
            }
            if (last)
                setValues(QStringLiteral("OBD-II freeze frame (Mode 02)"), *rows);
        });
    }
}

void ScannerViewModel::obdVehicleInfo()
{
    const Rows rows = std::make_shared<QVariantList>();
    struct Item
    {
        const char *request;
        const char *name;
    };
    static const Item kItems[] = {{"09 02", "VIN"}, {"09 04", "Calibration ID"}, {"09 0A", "ECU name"}};
    for (const Item &item : kItems) {
        const QString name = QString::fromLatin1(item.name);
        const bool last = &item == &kItems[2];
        send(DiagId::Functional, hex(item.request), [this, rows, name, last](const DiagResult &r) {
            for (const DiagResponse &rsp : r.responses) {
                QByteArray text = rsp.data.mid(3);
                text.replace('\0', ' ');
                rows->append(valueRow(rsp.ecu, name, QString::fromLatin1(text).trimmed(), {}));
            }
            if (last)
                setValues(QStringLiteral("OBD-II vehicle information (Mode 09)"), *rows);
        });
    }
}

// --- UDS ----------------------------------------------------------------------

void ScannerViewModel::udsSession(int type)
{
    QByteArray request = hex("10 01");
    request[1] = static_cast<char>(type);
    send(targetId(), request);
}

void ScannerViewModel::udsUnlock()
{
    const quint32 id = targetId();
    send(id, hex("27 01"), [this, id](const DiagResult &r) {
        const DiagResponse *rsp = r.positive();
        if (!rsp || rsp->data.size() < 6)
            return;
        quint32 seed = 0;
        for (int i = 2; i < 6; ++i)
            seed = (seed << 8) | static_cast<quint8>(rsp->data[i]);
        if (seed == 0) {
            addLog(QStringLiteral("info"), QStringLiteral("Seed is zero: the ECU is already unlocked"));
            return;
        }
        const quint32 key = securityKeyFromSeed(seed);
        addLog(QStringLiteral("info"),
            QStringLiteral("Key = rotl32(seed ^ 0x5EC0DE5A, 5) + 0x1234ABCD = 0x%1").arg(key, 8, 16, QLatin1Char('0')));
        QByteArray request = hex("27 02");
        for (int shift = 24; shift >= 0; shift -= 8)
            request.append(static_cast<char>((key >> shift) & 0xFF));
        send(id, request);
    });
}

void ScannerViewModel::udsReset()
{
    send(targetId(), hex("11 01"));
}

void ScannerViewModel::udsReadDtcs(int statusMask)
{
    QByteArray request = hex("19 02 00");
    request[2] = static_cast<char>(statusMask);
    const QString ecu = DiagnosticTester::ecuName(targetId());
    send(targetId(), request, [this, ecu, statusMask](const DiagResult &r) {
        QVariantList rows;
        if (const DiagResponse *rsp = r.positive())
            for (const DtcInfo &d : parseUdsDtcList(rsp->data))
                rows.append(dtcRow(d, ecu, false, m_app->sim()));
        setDtcs(QStringLiteral("%1: DTCs matching status mask 0x%2 (UDS 19 02)")
                    .arg(ecu)
                    .arg(statusMask, 2, 16, QLatin1Char('0')),
            rows);
    });
}

void ScannerViewModel::udsSupportedDtcs()
{
    const QString ecu = DiagnosticTester::ecuName(targetId());
    send(targetId(), hex("19 0A"), [this, ecu](const DiagResult &r) {
        QVariantList rows;
        if (const DiagResponse *rsp = r.positive())
            for (const DtcInfo &d : parseUdsDtcList(rsp->data))
                rows.append(dtcRow(d, ecu, false, m_app->sim()));
        setDtcs(QStringLiteral("%1: all supported DTCs (UDS 19 0A)").arg(ecu), rows);
    });
}

void ScannerViewModel::udsClearDtcs()
{
    send(targetId(), hex("14 FF FF FF"), [this](const DiagResult &) { udsReadDtcs(0x0D); });
}

void ScannerViewModel::udsSnapshot(const QString &dtcText)
{
    const quint32 code = dtcFromString(dtcText);
    if (code == 0xFFFFFFFF)
        return;
    QByteArray dtcBytes;
    dtcBytes.append(static_cast<char>(code >> 16));
    dtcBytes.append(static_cast<char>(code >> 8));
    dtcBytes.append(static_cast<char>(code));
    const QString ecu = DiagnosticTester::ecuName(targetId());
    const Rows rows = std::make_shared<QVariantList>();
    send(targetId(), hex("19 04") + dtcBytes + hex("01"), [rows, ecu](const DiagResult &r) {
        if (const DiagResponse *rsp = r.positive())
            for (const DecodedValue &v : parseSnapshot(rsp->data))
                rows->append(valueRow(ecu, v.name, v.value, v.unit));
    });
    send(targetId(), hex("19 06") + dtcBytes + hex("01"), [this, rows, ecu, dtcText](const DiagResult &r) {
        const DiagResponse *rsp = r.positive();
        if (rsp && rsp->data.size() >= 9) {
            rows->append(valueRow(ecu, QStringLiteral("Occurrence counter"),
                QString::number(static_cast<quint8>(rsp->data[7])), {}));
            rows->append(valueRow(ecu, QStringLiteral("Aging counter (fault-free cycles)"),
                QString::number(static_cast<quint8>(rsp->data[8])), {}));
        }
        setValues(QStringLiteral("%1 %2: snapshot and extended data (UDS 19 04 / 19 06)").arg(ecu, dtcText),
            *rows);
    });
}

void ScannerViewModel::udsIdentification()
{
    const QString ecu = DiagnosticTester::ecuName(targetId());
    send(targetId(), hex("22 F1 90 F1 87 F1 95 F1 8C F1 86"), [this, ecu](const DiagResult &r) {
        QVariantList rows;
        if (const DiagResponse *rsp = r.positive())
            for (const DecodedValue &v : parseDataResponse(rsp->data))
                rows.append(valueRow(ecu, v.name, v.value, v.unit));
        setValues(QStringLiteral("%1: identification (UDS 22)").arg(ecu), rows);
    });
}

void ScannerViewModel::udsLiveData()
{
    QByteArray request = hex("22");
    auto dids = liveDids(m_target);
    if (m_target == 0) {
        auto &sim = m_app->sim();
        if (sim.vehicle().oilSwitchWired)
            dids << 0x103A << 0x103B;
        else if (sim.sensors().eop.config().fitted)
            dids << 0x1005;
    }
    if (m_app->manualTransmission() && m_target == 0) dids << 0x1020 << 0x1021;
    if (m_app->motorcycle() && m_target == 0) dids << 0x1022 << 0x1023 << 0x1024 << 0x1025;
    if (m_target == 2) // wheel speed DIDs 0x3001..0x3004 exist only for fitted wheels
        for (int i = 0; i < 4; ++i)
            if (!m_app->sim().vehicle().params().wheelFitted[static_cast<size_t>(i)])
                dids.removeAll(static_cast<quint16>(0x3001 + i));
    for (quint16 did : dids) {
        request.append(static_cast<char>(did >> 8));
        request.append(static_cast<char>(did & 0xFF));
    }
    request.append(hex("F1 86"));
    const QString ecu = DiagnosticTester::ecuName(targetId());
    send(targetId(), request, [this, ecu](const DiagResult &r) {
        QVariantList rows;
        if (const DiagResponse *rsp = r.positive())
            for (const DecodedValue &v : parseDataResponse(rsp->data))
                if (v.did != DiagnosticServer::kDidActiveSession)
                    rows.append(valueRow(ecu, v.name, v.value, v.unit));
        setValues(QStringLiteral("%1: live data (UDS 22)").arg(ecu), rows);
    });
}

void ScannerViewModel::udsIoControl(int did, int state)
{
    QByteArray request = hex("2F");
    request.append(static_cast<char>(did >> 8));
    request.append(static_cast<char>(did & 0xFF));
    if (state < 0) {
        request.append('\0'); // returnControlToECU
    } else {
        request.append(static_cast<char>(0x03)); // shortTermAdjustment
        request.append(static_cast<char>(state ? 1 : 0));
    }
    send(targetId(), request);
}

void ScannerViewModel::udsReadDid(int did)
{
    QByteArray request = hex("22");
    request.append(static_cast<char>(did >> 8));
    request.append(static_cast<char>(did & 0xFF));
    const QString ecu = DiagnosticTester::ecuName(targetId());
    send(targetId(), request, [this, ecu, did](const DiagResult &r) {
        QVariantList rows;
        if (const DiagResponse *rsp = r.positive()) {
            for (const DecodedValue &v : parseDataResponse(rsp->data))
                rows.append(valueRow(ecu, v.name, v.value, v.unit));
            if (rsp->data.size() > 3)
                emit didRead(did, QString::fromLatin1(rsp->data.mid(3).toHex(' ').toUpper()));
        }
        if (!rows.isEmpty())
            setValues(QStringLiteral("%1: read data (UDS 22)").arg(ecu), rows);
    });
}

void ScannerViewModel::udsWriteDid(int did, const QString &hexData)
{
    const QByteArray data = fromHex(hexData);
    if (data.isEmpty()) {
        addLog(QStringLiteral("error"), QStringLiteral("Not a valid hex string: '%1'").arg(hexData));
        return;
    }
    QByteArray request = hex("2E");
    request.append(static_cast<char>(did >> 8));
    request.append(static_cast<char>(did & 0xFF));
    request.append(data);
    send(targetId(), request);
}

void ScannerViewModel::udsRoutine(int id, int type)
{
    QByteArray request = hex("31");
    request.append(static_cast<char>(std::clamp(type, 1, 3)));
    request.append(static_cast<char>(id >> 8));
    request.append(static_cast<char>(id & 0xFF));
    const QString ecu = DiagnosticTester::ecuName(targetId());
    send(targetId(), request, [this, ecu, id](const DiagResult &r) {
        const DiagResponse *rsp = r.positive();
        if (!rsp || rsp->data.size() < 5)
            return;
        const QByteArray &d = rsp->data;
        QVariantList rows{valueRow(ecu, QStringLiteral("Routine 0x%1").arg(id, 4, 16, QLatin1Char('0')),
            routineStatusText(static_cast<quint8>(d[4])), {})};
        if (id == Bcm::kTpmsRelearn && d.size() >= 6) {
            // Status record: state, then one bit per wheel whose sensor ID was learned.
            static const char *kWheels[4] = {"FL", "FR", "RL", "RR"};
            QStringList learned;
            for (int i = 0; i < 4; ++i)
                learned << (static_cast<quint8>(d[5]) & (1u << i) ? QLatin1String(kWheels[i]) : QLatin1String("--"));
            rows.append(valueRow(ecu, QStringLiteral("Sensors learned"), learned.join(QLatin1Char(' ')), {}));
        } else if (d.size() >= 7) {
            rows.append(valueRow(ecu, QStringLiteral("Learned value"),
                QString::number(((static_cast<quint8>(d[5]) << 8) | static_cast<quint8>(d[6])) / 1000.0, 'f', 3),
                QStringLiteral("V")));
        }
        setValues(QStringLiteral("%1: routine control (UDS 31)").arg(ecu), rows);
    });
}

void ScannerViewModel::sendRaw(const QString &hexText, bool functional)
{
    const QByteArray request = fromHex(hexText);
    if (request.isEmpty()) {
        addLog(QStringLiteral("error"), QStringLiteral("Not a valid hex string: '%1'").arg(hexText));
        return;
    }
    send(functional ? DiagId::Functional : targetId(), request);
}

void ScannerViewModel::poll()
{
    if (m_pollMode == 0 || tester().busy())
        return;
    m_background = true;
    if (m_pollMode == 1)
        obdLiveData();
    else
        udsLiveData();
    m_background = false;
}
