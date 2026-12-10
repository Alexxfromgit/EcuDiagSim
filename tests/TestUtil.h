#pragma once

#include "sim/Simulation.h"
#include "tester/Decode.h"

#include <QMetaMethod>
#include <QTest>

namespace testutil {

using namespace ecusim;

inline QByteArray hex(const char *text)
{
    return fromHex(QString::fromLatin1(text));
}

/// Sends a diagnostic request and runs the simulation until the exchange is complete.
inline DiagResult exchange(Simulation &sim, quint32 requestId, const QByteArray &request)
{
    DiagResult result;
    bool done = false;
    sim.tester().request(requestId, request, [&](const DiagResult &r) {
        result = r;
        done = true;
    });
    sim.runUntil([&] { return done; }, 10000);
    return result;
}

/// Physical request; returns the response bytes (empty on timeout).
inline QByteArray ask(Simulation &sim, quint32 requestId, const char *requestHex)
{
    const DiagResult r = exchange(sim, requestId, hex(requestHex));
    return r.responses.isEmpty() ? QByteArray() : r.responses.first().data;
}

/// Extended session and security access, as the scan tool does it.
inline void unlockEcu(Simulation &sim, quint32 requestId)
{
    QCOMPARE(ask(sim, requestId, "10 03").left(2), hex("50 03"));
    const QByteArray seed = ask(sim, requestId, "27 01");
    QCOMPARE(seed.size(), 6);
    quint32 value = 0;
    for (int i = 2; i < 6; ++i)
        value = (value << 8) | static_cast<quint8>(seed[i]);
    const quint32 key = securityKeyFromSeed(value);
    QByteArray request = hex("27 02");
    for (int shift = 24; shift >= 0; shift -= 8)
        request.append(static_cast<char>((key >> shift) & 0xFF));
    QCOMPARE(exchange(sim, requestId, request).responses.value(0).data, hex("67 02"));
}

/// Ignition on, warm engine running, bulb check over.
inline void startEngine(Simulation &sim)
{
    sim.driver().ignition = Ignition::On;
    sim.vehicle().setCoolantTemp(88.0);
    sim.vehicle().setTransTemp(75.0);
    sim.requestEngineStart();
    QVERIFY(sim.runUntil([&] { return sim.ecm().engineRunning(); }, 5000));
    sim.run(3500);
}

/// Accelerates in D until the given speed is reached, then holds a light throttle.
inline void driveTo(Simulation &sim, double kph, double throttle = 0.4)
{
    sim.driver().selector = Selector::D;
    sim.driver().throttlePedal = throttle;
    QVERIFY(sim.runUntil([&] { return sim.vehicle().speedKph() >= kph; }, 60000));
    sim.driver().throttlePedal = 0.15;
}

inline void ignitionCycle(Simulation &sim, int offMs = 500)
{
    sim.driver().ignition = Ignition::Off;
    sim.run(offMs);
    sim.driver().ignition = Ignition::On;
    sim.run(100);
}

/// Arguments for one shard of a test class: with ECUSIM_TEST_SHARD="index/count" (index from
/// 0), every count-th test function starting at index; otherwise the command line unchanged.
/// *empty is set when the shard has no functions. ctest runs a long suite as several entries,
/// each within its own timeout (see ecusim_add_test SHARDS in CMakeLists.txt).
inline QStringList shardArguments(const QMetaObject &test, int argc, char **argv, bool *empty)
{
    QStringList arguments;
    for (int i = 0; i < argc; ++i)
        arguments.append(QString::fromLocal8Bit(argv[i]));
    *empty = false;
    const QStringList shard = qEnvironmentVariable("ECUSIM_TEST_SHARD").split(QLatin1Char('/'));
    bool indexOk = false, countOk = false;
    const int index = shard.value(0).toInt(&indexOk), count = shard.value(1).toInt(&countOk);
    if (shard.size() != 2 || !indexOk || !countOk || count < 1 || index < 0 || index >= count)
        return arguments;
    int function = 0;
    bool selected = false;
    for (int i = test.methodOffset(); i < test.methodCount(); ++i) {
        const QMetaMethod method = test.method(i);
        const QByteArray name = method.name();
        if (method.methodType() != QMetaMethod::Slot || method.access() != QMetaMethod::Private
            || method.parameterCount() != 0 || name.endsWith("_data") || name == "initTestCase"
            || name == "cleanupTestCase" || name == "init" || name == "cleanup")
            continue;
        if (function++ % count == index) {
            arguments.append(QString::fromLatin1(name));
            selected = true;
        }
    }
    *empty = !selected;
    return arguments;
}

} // namespace testutil

/// QTEST_GUILESS_MAIN that honours ECUSIM_TEST_SHARD (testutil::shardArguments).
#define ECUSIM_TEST_SHARDED_MAIN(TestObject) \
    int main(int argc, char *argv[]) \
    { \
        QCoreApplication app(argc, argv); \
        TestObject tc; \
        QTEST_SET_MAIN_SOURCE_PATH \
        bool empty = false; \
        const QStringList arguments = testutil::shardArguments(tc.staticMetaObject, argc, argv, &empty); \
        return empty ? 0 : QTest::qExec(&tc, arguments); \
    }
