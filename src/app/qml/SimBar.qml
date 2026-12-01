import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import EcuDiagSim

Rectangle {
    id: root
    implicitHeight: 46
    color: Theme.panel
    border.color: Theme.border
    radius: Theme.radius

    signal settingsRequested()

    readonly property var speeds: [0.25, 0.5, 1, 2, 5, 10]
    // Fresh vehicle that has never run: the Run button invites a click.
    readonly property bool waiting: !App.running && App.simTime === 0 && !App.replaying
    // Below this width (1366x768 laptops) the less important items give way.
    readonly property bool compact: width < 1450

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        spacing: 10

        Text {
            visible: !root.compact
            text: "ECU DIAGNOSTICS SIMULATOR"
            color: Theme.text
            font { pixelSize: 13; bold: true; letterSpacing: 1.5 }
        }
        Rectangle { visible: !root.compact; width: 1; Layout.fillHeight: true; Layout.margins: 10; color: Theme.border }

        VehicleChooser { Layout.preferredWidth: root.width < 1100 ? 172 : 200 }

        Button {
            id: runButton
            text: App.running ? "❚❚  Pause" : "▶  Run"
            highlighted: !App.running
            implicitWidth: 96
            onClicked: App.running = !App.running
            ToolTip.visible: hovered
            ToolTip.text: App.running ? "Pause the simulation (Space)" : "Start the simulation (Space)"
            // Soft breathing ring while the simulation waits for its first start.
            Rectangle {
                z: -1
                anchors.centerIn: parent
                width: parent.width + 8; height: parent.height + 8
                radius: 8
                color: "transparent"
                border.color: Theme.accent
                border.width: 2
                visible: root.waiting
                // With reduced motion the ring stays, steady, instead of breathing.
                opacity: App.reducedMotion ? 0.6 : 0
                SequentialAnimation on opacity {
                    running: root.waiting && !App.reducedMotion
                    loops: Animation.Infinite
                    NumberAnimation { from: 0.0; to: 0.7; duration: 900; easing.type: Easing.InOutSine }
                    NumberAnimation { from: 0.7; to: 0.0; duration: 900; easing.type: Easing.InOutSine }
                }
            }
        }
        Button {
            visible: root.width >= 1150
            text: "Step 10 ms"
            onClicked: App.step(10)
            ToolTip.visible: hovered
            ToolTip.text: "Pause and advance one ABS/ECM cycle"
        }
        Button { visible: !root.compact; text: "Step 100 ms"; onClicked: App.step(100) }

        Text { text: "Speed"; color: Theme.textDim; font.pixelSize: 12 }
        ComboBox {
            implicitWidth: 86
            model: root.speeds.map(s => s + "×")
            currentIndex: {
                let best = -1
                for (let i = 0; i < root.speeds.length; ++i)
                    if (Math.abs(root.speeds[i] - App.speedFactor) < 0.01)
                        best = i
                return best
            }
            // Also shows factors set from the command line that are not in the list (e.g. --speed 4).
            displayText: App.speedFactor + "×"
            onActivated: index => App.speedFactor = root.speeds[index]
        }

        Rectangle { width: 1; Layout.fillHeight: true; Layout.margins: 10; color: Theme.border }

        Text { visible: !root.compact; text: "Sim time"; color: Theme.textDim; font.pixelSize: 12 }
        Text {
            text: App.simTime.toFixed(2) + " s"
            color: Theme.text
            font { family: Theme.mono; pixelSize: 14 }
            Layout.preferredWidth: 80
        }

        Text { visible: root.width >= 1200; text: "Bus load"; color: Theme.textDim; font.pixelSize: 12 }
        Rectangle {
            visible: root.width >= 1200
            Layout.preferredWidth: 90
            height: 10
            radius: 5
            color: Theme.inset
            border.color: Theme.border
            Rectangle {
                width: Math.max(0, Math.min(1, App.busLoad)) * parent.width
                height: parent.height
                radius: 5
                color: App.busLoad > 0.7 ? Theme.error : (App.busLoad > 0.4 ? Theme.warn : Theme.ok)
            }
        }
        // Takes the free space and gives it up first when the window is narrow.
        Text {
            Layout.fillWidth: true
            Layout.minimumWidth: 50
            text: (App.busLoad * 100).toFixed(1) + " %   " + App.frameRate.toFixed(0) + " frames/s   500 kbit/s"
            color: Theme.textDim
            font { family: Theme.mono; pixelSize: 12 }
            elide: Text.ElideRight
        }

        Chip {
            visible: App.replaying
            text: "REPLAY " + (App.replayProgress * 100).toFixed(0) + " %"
            tone: Theme.violet
        }
        Button { visible: App.replaying; text: "Stop replay"; onClicked: App.stopReplay() }
        Chip {
            visible: App.scenarioState === "running"
            text: "LESSON RUNNING"
            tone: Theme.accent
        }
        Chip {
            visible: !App.running && !root.waiting
            text: "PAUSED"
            tone: Theme.warn
        }
        ToolButton {
            id: versionButton
            text: "v" + App.updates.currentVersion + (App.updates.updateReady ? "  ●" : "")
            font.pixelSize: 12
            onClicked: versionMenu.open()
            ToolTip.visible: hovered
            ToolTip.text: App.updates.updateReady ? "Version " + App.updates.readyVersion + " is ready to install"
                                                  : "Version and updates"
            Menu {
                id: versionMenu
                y: versionButton.height
                MenuItem {
                    text: App.updates.busy ? "Checking for updates…" : "Check for updates"
                    enabled: !App.updates.busy
                    onTriggered: App.updates.check()
                }
                MenuItem {
                    text: "Check automatically at start"
                    checkable: true
                    checked: App.updates.autoCheck
                    enabled: App.updates.canUpdate
                    onToggled: App.updates.autoCheck = checked
                }
                MenuItem {
                    text: "Restart to update to " + App.updates.readyVersion
                    visible: App.updates.readyVersion !== ""
                    height: visible ? implicitHeight : 0
                    onTriggered: App.updates.restartToUpdate()
                }
                MenuSeparator {}
                MenuItem {
                    text: "Release notes"
                    onTriggered: Qt.openUrlExternally(App.updates.releaseNotesUrl)
                }
            }
        }
        ToolButton {
            text: "⚙"
            font.pixelSize: 16
            onClicked: root.settingsRequested()
            ToolTip.visible: hovered
            ToolTip.text: "Settings: vehicle equipment, start-up, display (Ctrl+,)"
        }
        Button {
            text: "Reset"
            onClicked: App.reset()
            ToolTip.visible: hovered
            ToolTip.text: "New vehicle: clears faults, fault memories and the trace"
        }
    }
}
