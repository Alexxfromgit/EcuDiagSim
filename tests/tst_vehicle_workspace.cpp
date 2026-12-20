// Native QML regression checks. The original 2D view is real; the 3D renderer is a
// test double so lifecycle/navigation checks run on CI without WebEngine or a GPU.
#include "AppController.h"
#include "AddonTestUtil.h"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <functional>

class tst_VehicleWorkspace : public QObject
{
    Q_OBJECT
private slots:
    void diagramAndLifecycle();
};

void tst_VehicleWorkspace::diagramAndLifecycle()
{
    QTemporaryDir settings, qml;
    QVERIFY(settings.isValid() && qml.isValid());
    QCoreApplication::setOrganizationName(QStringLiteral("EcuDiagSimWorkspaceTest"));
    QCoreApplication::setApplicationName(QStringLiteral("tst_vehicle_workspace"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    qputenv("ECUSIM_ADDONS_DIR", settings.filePath(QStringLiteral("addons")).toUtf8());
    writeProfileAddonFixtures(settings.filePath(QStringLiteral("addons")));
    const auto profileAddon = writeAddonFixture(settings.filePath(QStringLiteral("addons")), "profile-test", "profile-test-car", "automatic-car");
    QFile profile(QStringLiteral(ECUSIM_SOURCE_DIR "/tests/fixtures/profile-car/profile.json"));
    QVERIFY(profile.open(QIODevice::ReadOnly));
    writeAddonFile(profileAddon, QStringLiteral("profile.json"), profile.readAll());
    QFile manifestFile(QDir(profileAddon).filePath(QStringLiteral("addon.json")));
    QVERIFY(manifestFile.open(QIODevice::ReadOnly));
    auto manifest = QJsonDocument::fromJson(manifestFile.readAll()).object(); manifestFile.close();
    auto vehicles = manifest.value(QStringLiteral("vehicles")).toArray();
    auto vehicle = vehicles.at(0).toObject(); vehicle[QStringLiteral("profile")] = QStringLiteral("profile.json");
    vehicles[0] = vehicle; manifest[QStringLiteral("vehicles")] = vehicles; manifest[QStringLiteral("schemaVersion")] = 2;
    writeAddonManifest(profileAddon, manifest);
    QQuickStyle::setStyle(QStringLiteral("Fusion"));
    AppController app;
    QVERIFY(app.waitForAddons());
    app.setRunning(false);
    app.setReducedMotion(true);
    qmlRegisterSingletonInstance("EcuDiagSim", 1, 0, "App", &app);
    const QDir sources(QStringLiteral(ECUSIM_QML_SOURCE_DIR));
    for (const QString &file : sources.entryList({QStringLiteral("*.qml")}, QDir::Files))
        if (file != QLatin1String("Vehicle3D.qml")) QVERIFY(QFile::copy(sources.filePath(file), qml.filePath(file)));
    QFile directory(qml.filePath(QStringLiteral("qmldir")));
    QVERIFY(directory.open(QIODevice::WriteOnly));
    directory.write("singleton Theme 1.0 Theme.qml\n"); directory.close();
    QFile stub(qml.filePath(QStringLiteral("Vehicle3D.qml")));
    QVERIFY(stub.open(QIODevice::WriteOnly));
    stub.write("import QtQuick\nItem { objectName: 'testVehicle3D'; signal targetPicked(string id); signal ecuPicked(int index); signal fallbackRequested() }\n");
    stub.close();
    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl::fromLocalFile(qml.filePath(QStringLiteral("VehicleWorkspace.qml"))));
    std::unique_ptr<QObject> object(component.create());
    QVERIFY2(object, qPrintable(component.errorString()));
    auto *workspace = qobject_cast<QQuickItem *>(object.get());
    QVERIFY(workspace);
    QQuickWindow window;
    window.resize(450, 800); workspace->setParentItem(window.contentItem());
    workspace->setSize(QSizeF(450, 800)); window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *loader = workspace->findChild<QObject *>(QStringLiteral("vehicleViewLoader"));
    auto *expanded = workspace->findChild<QObject *>(QStringLiteral("vehicleExpandedDialog"));
    QVERIFY(loader && expanded);
    auto view = [&] { return qvariant_cast<QQuickItem *>(loader->property("item")); };
    QTRY_VERIFY(view());
    auto *diagram = view();
    QCOMPARE(diagram->property("title").toString(), QStringLiteral("Vehicle"));
    QVERIFY(diagram->property("waiting").toBool());
    QVERIFY(!workspace->findChild<QObject *>(QStringLiteral("vehicle3DButton"))->property("enabled").toBool());
    QSignalSpy targets(workspace, SIGNAL(targetPicked(QString))), ecus(workspace, SIGNAL(ecuPicked(int)));
    // Repeater delegates belong to the visual tree, not necessarily the QObject ownership tree.
    std::function<QQuickItem *(QQuickItem *, const QString &)> findVisual = [&](QQuickItem *parent, const QString &name) -> QQuickItem * {
        if (parent->objectName() == name) return parent;
        for (auto *child : parent->childItems()) if (auto *found = findVisual(child, name)) return found;
        return nullptr;
    };
    auto click = [&](QObject *item) {
        auto *visual = qobject_cast<QQuickItem *>(item);
        QVERIFY(visual && visual->isVisible());
        QTest::mouseClick(&window, Qt::LeftButton, {}, visual->mapToScene(QPointF(visual->width() / 2, visual->height() / 2)).toPoint());
    };
    click(findVisual(diagram, QStringLiteral("vehiclePausedPromptDismiss")));
    QTRY_VERIFY(!findVisual(diagram, QStringLiteral("vehiclePausedPrompt"))->property("shown").toBool());
    click(findVisual(diagram, QStringLiteral("vehicleTarget:wss_fl")));
    QTRY_COMPARE(targets.count(), 1); QCOMPARE(targets.last().at(0).toString(), QStringLiteral("wss_fl"));
    click(findVisual(diagram, QStringLiteral("vehicleEcu:ABS")));
    QTRY_COMPARE(ecus.count(), 1); QCOMPARE(ecus.last().at(0).toInt(), 2);
    app.setIgnition(1); app.setHeadlamps(2); app.setHighBeam(true); app.setBrake(60); app.setSelector(1); app.step(1500);
    QTRY_VERIFY(diagram->property("lowLeft").toBool());
    QVERIFY(diagram->property("lowRight").toBool() && diagram->property("highLeft").toBool()
        && diagram->property("highRight").toBool());
    QVERIFY(diagram->property("braking").toBool() && diagram->property("reversing").toBool());
    QVERIFY(app.injectFault(QStringLiteral("bulb_low_left"), QStringLiteral("failure"), {}, {})); app.step(40);
    QTRY_VERIFY(!diagram->property("lowLeft").toBool());
    QVERIFY(diagram->property("lowRight").toBool());
    QVERIFY(app.injectFault(QStringLiteral("bcm"), QStringLiteral("power_loss"), {}, {})); app.step(100);
    QTRY_VERIFY(!diagram->property("lowRight").toBool());
    QVERIFY(!diagram->property("highLeft").toBool() && !diagram->property("highRight").toBool());
    QVERIFY(diagram->property("braking").toBool() && diagram->property("reversing").toBool());
    app.clearAllFaults(); app.step(100);
    const QStringList packs{QStringLiteral("engine_obd"), QStringLiteral("tpms"), QStringLiteral("srs"), QStringLiteral("esc")};
    for (int mask = 0; mask < 16; ++mask) {
        QStringList fitted;
        for (int bit = 0; bit < packs.size(); ++bit) if (mask & (1 << bit)) fitted.append(packs.at(bit));
        app.setEquipment(fitted);
        const auto spots = qvariant_cast<QJSValue>(diagram->property("spots")).toVariant().toList();
        QStringList ids;
        for (const QVariant &spot : spots) ids.append(spot.toMap().value(QStringLiteral("id")).toString());
        QCOMPARE(ids.contains(QStringLiteral("maf")), fitted.contains(QStringLiteral("engine_obd")));
        QCOMPARE(ids.contains(QStringLiteral("tpms_fl")), fitted.contains(QStringLiteral("tpms")));
        QCOMPARE(ids.contains(QStringLiteral("airbag_driver")), fitted.contains(QStringLiteral("srs")));
        QCOMPARE(ids.contains(QStringLiteral("yaw")), fitted.contains(QStringLiteral("esc")));
    }
    const QVariantMap state = app.vehicle();
    const double clock = app.simTime();
    workspace->setProperty("threeDAvailable", true);
    click(workspace->findChild<QObject *>(QStringLiteral("vehicle3DButton")));
    QTRY_VERIFY(view() && view()->objectName() == QLatin1String("testVehicle3D"));
    workspace->setVisible(false); QVERIFY(!view()->isVisible());
    workspace->setVisible(true); QVERIFY(view()->isVisible());
    click(workspace->findChild<QObject *>(QStringLiteral("vehicleDiagramButton")));
    QTRY_VERIFY(view() && view()->property("title").toString() == QLatin1String("Vehicle"));
    click(workspace->findChild<QObject *>(QStringLiteral("vehicle3DButton")));
    QTRY_VERIFY(view() && view()->objectName() == QLatin1String("testVehicle3D"));
    auto *threeD = view();
    click(workspace->findChild<QObject *>(QStringLiteral("vehicleExpandButton")));
    QTRY_VERIFY(expanded->property("visible").toBool());
    QCOMPARE(view(), threeD);
    QVERIFY(QMetaObject::invokeMethod(threeD, "targetPicked", Q_ARG(QString, QStringLiteral("ect"))));
    QTRY_VERIFY(!expanded->property("visible").toBool());
    QCOMPARE(view(), threeD); QCOMPARE(targets.last().at(0).toString(), QStringLiteral("ect"));
    QVERIFY(QMetaObject::invokeMethod(workspace, "open3D"));
    QTRY_VERIFY(expanded->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(threeD, "ecuPicked", Q_ARG(int, 0)));
    QTRY_VERIFY(!expanded->property("visible").toBool()); QCOMPARE(ecus.last().at(0).toInt(), 0);
    QVERIFY(QMetaObject::invokeMethod(threeD, "fallbackRequested"));
    QTRY_VERIFY(view() && view()->property("title").toString() == QLatin1String("Vehicle"));
    QVERIFY(!workspace->property("show3D").toBool());
    click(findVisual(view(), QStringLiteral("vehiclePausedPromptDismiss")));
    QTRY_VERIFY(!findVisual(view(), QStringLiteral("vehiclePausedPrompt"))->property("shown").toBool());
    const int picked = targets.count();
    click(findVisual(view(), QStringLiteral("vehicleTarget:wss_fl")));
    QTRY_COMPARE(targets.count(), picked + 1);
    QCOMPARE(app.simTime(), clock); QCOMPARE(app.vehicle(), state);
    app.setEquipment({});
    app.setVehicleId(QStringLiteral("test-motorcycle"));
    QTRY_VERIFY(view() && view()->property("title").toString() == QLatin1String("Motorcycle"));
    app.setVehicleId(QStringLiteral("test-manual-car"));
    QTRY_VERIFY(view() && view()->property("title").toString() == QLatin1String("Vehicle"));
    app.setVehicleId(QStringLiteral("sedan"));

    app.setVehicleId(QStringLiteral("profile-test-car"));
    app.setHeadlamps(2); app.step(40);
    QTRY_VERIFY(view()->property("lowLeft").toBool());
    QVERIFY(app.injectFault(QStringLiteral("el_hl_lo_l"), QStringLiteral("open"), {}, {}));
    app.step(40);
    QTRY_VERIFY(!view()->property("lowLeft").toBool());
    QVERIFY(view()->property("lowRight").toBool());
    app.clearFault(QStringLiteral("el_hl_lo_l")); app.step(40);
    QTRY_VERIFY(view()->property("lowLeft").toBool());
    app.setHeadlamps(0); app.step(40);
    QQmlComponent faultsComponent(&engine, QUrl::fromLocalFile(qml.filePath(QStringLiteral("FaultsPanel.qml"))));
    std::unique_ptr<QObject> faults(faultsComponent.create());
    QVERIFY2(faults, qPrintable(faultsComponent.errorString()));
    auto *positive = faults->findChild<QObject *>(QStringLiteral("electricalPositiveProbe"));
    auto *negative = faults->findChild<QObject *>(QStringLiteral("electricalNegativeProbe"));
    auto *meter = faults->findChild<QObject *>(QStringLiteral("electricalVoltageReading"));
    QVERIFY(positive && negative && meter);
    QTRY_COMPARE(positive->property("currentValue").toString(), QStringLiteral("battery"));
    QTRY_COMPARE(negative->property("currentValue").toString(), QStringLiteral("ground"));
    const auto probeIndex = [&](const QString &id) {
        const auto nodes = app.electricalNodes();
        for (int i = 0; i < nodes.size(); ++i) if (nodes.at(i).toMap().value(QStringLiteral("id")) == id) return i;
        return -1;
    };
    positive->setProperty("currentIndex", probeIndex(QStringLiteral("pump_pin2")));
    negative->setProperty("currentIndex", probeIndex(QStringLiteral("gnd_pump")));
    app.setIgnition(1); app.step(100);
    QTRY_VERIFY(meter->property("text").toString().endsWith(QStringLiteral(" V")));
    auto *battery = faults->findChild<QObject *>(QStringLiteral("electricalBatteryState"));
    QVERIFY(battery);
    QTRY_VERIFY(battery->property("text").toString().contains(QStringLiteral("% charged  ·  discharging")));
    QVERIFY(app.injectFault(QStringLiteral("el_gnd_pump"), QStringLiteral("resistance"), QStringLiteral("2"), {}));
    app.step(100);
    QCOMPARE(positive->property("currentValue").toString(), QStringLiteral("pump_pin2"));
    QCOMPARE(negative->property("currentValue").toString(), QStringLiteral("gnd_pump"));
    QTRY_VERIFY(meter->property("text").toString().section(u' ', 0, 0).toDouble() < 9);
    QVERIFY(app.injectFault(QStringLiteral("el_gnd_pump"), QStringLiteral("open"), {}, {}));
    QVERIFY(app.injectFault(QStringLiteral("el_inertia_switch"), QStringLiteral("open"), {}, {})); app.step(20);
    QTRY_COMPARE(meter->property("text").toString(), QStringLiteral("Floating / no voltage reference"));
    app.setVehicleId(QStringLiteral("sedan"));
}


QTEST_MAIN(tst_VehicleWorkspace)
#include "tst_vehicle_workspace.moc"
