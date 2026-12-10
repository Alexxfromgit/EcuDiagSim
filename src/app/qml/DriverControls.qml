import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import EcuDiagSim

Panel {
    id: root
    title: "Driver"
    subtitle: App.motorcycle ? "rider controls · generic motorcycle training" : "what you would do behind the wheel"

    readonly property var v: App.vehicle

    component Caption: Text {
        color: Theme.textDim
        font { pixelSize: 11; bold: true }
        Layout.preferredWidth: 74
    }

    // Scrolls when the window is too short for all controls (small laptop screens). Each row
    // is capped at the column width, otherwise rows keep their natural width and run off the side.
    Flickable {
        id: scroller
        readonly property bool overflows: contentHeight > height
        anchors.fill: parent
        clip: true
        contentWidth: width
        contentHeight: column.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: scroller.overflows ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded }

    ColumnLayout {
        id: column
        width: scroller.width - (scroller.overflows ? 14 : 0) // room for the scroll bar
        spacing: 10

        // --- ignition and engine ---
        RowLayout {
            Layout.fillWidth: true
            Layout.maximumWidth: column.width
            spacing: 8
            Caption { text: "Ignition" }
            Switch {
                checked: App.ignition === 1
                text: checked ? "On" : "Off"
                onToggled: App.ignition = checked ? 1 : 0
            }
            Button {
                text: root.v.cranking ? "Cranking…" : "Start engine"
                enabled: !root.v.engineRunning
                highlighted: App.ignition === 1 && !root.v.engineRunning
                onClicked: App.startEngine()
                ToolTip.visible: hovered
                ToolTip.text: App.motorcycle ? "Neutral, or in gear with the side stand up and the clutch pulled; engine stop switch in RUN, upright"
                    : App.manualTransmission ? "Neutral, or the clutch fully pulled" : "Needs the selector in P or N"
            }
            Chip {
                text: root.v.engineRunning ? "ENGINE RUNNING" : (root.v.cranking ? "STARTER" : "ENGINE OFF")
                tone: root.v.engineRunning ? Theme.ok : (root.v.cranking ? Theme.warn : Theme.textDim)
            }
            Item { Layout.fillWidth: true }
        }

        // --- restraints (airbag system only) ---
        RowLayout {
            visible: App.fitted.indexOf("srs") >= 0
            Layout.fillWidth: true
            Layout.maximumWidth: column.width
            spacing: 8
            Caption { text: "Seat belt" }
            Switch {
                checked: App.seatBelt
                text: checked ? "Buckled" : "Unbuckled"
                onToggled: App.seatBelt = checked
            }
            Item { Layout.fillWidth: true }
            Button {
                visible: !(root.v.airbagFired[0] || root.v.airbagFired[1])
                text: "Crash!"
                palette.button: "#5a1f26"
                onClicked: App.crash()
                ToolTip.visible: hovered
                ToolTip.text: "Frontal impact at the current speed. Above 20 km/h the airbags fire."
            }
            Button {
                visible: root.v.airbagFired[0] || root.v.airbagFired[1]
                text: "Replace airbags"
                onClicked: App.replaceAirbags()
                ToolTip.visible: hovered
                ToolTip.text: "Workshop: new airbags. The module keeps its crash record - it must be replaced too."
            }
        }

        // --- park brake and fuel ---
        RowLayout {
            Layout.fillWidth: true
            Layout.maximumWidth: column.width
            spacing: 8
            Caption { text: "Park brake"; visible: !App.motorcycle }
            Switch {
                visible: !App.motorcycle
                checked: App.parkBrake
                text: checked ? "Applied" : "Released"
                onToggled: App.parkBrake = checked
            }
            Item { Layout.fillWidth: true }
            Text {
                text: root.v.fuel.toFixed(1) + " l"
                color: root.v.fuel < root.v.lowFuelThreshold ? Theme.warn : Theme.textDim
                font { family: Theme.mono; pixelSize: 11 }
                ToolTip.visible: fuelHover.hovered
                ToolTip.text: "Fuel really in the tank, and what the injectors deliver now: "
                    + root.v.fuelRate.toFixed(2) + " l/h"
                HoverHandler { id: fuelHover }
            }
            Button {
                text: "Refuel"
                enabled: !root.v.engineRunning
                onClicked: App.refuel()
                ToolTip.visible: hovered
                ToolTip.text: "Fill the tank to " + App.cluster.tankLitres + " l (engine off)"
            }
        }

        // --- steering and road ---
        RowLayout {
            Layout.fillWidth: true
            Layout.maximumWidth: column.width
            spacing: 8
            Caption { text: App.motorcycle ? "Handlebar" : "Steering" }
            Slider {
                id: steeringSlider
                Layout.fillWidth: true
                from: App.steeringLock; to: -App.steeringLock // left on the left
                value: App.steering
                onMoved: App.steering = value
            }
            Text {
                text: (App.steering > 0.5 ? "◀ " : App.steering < -0.5 ? "▶ " : "") + Math.abs(App.steering).toFixed(0) + "°"
                color: Theme.text
                font { family: Theme.mono; pixelSize: 12 }
                Layout.preferredWidth: 52
                horizontalAlignment: Text.AlignRight
            }
            Button {
                text: "Centre"
                onClicked: App.steering = 0
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.maximumWidth: column.width
            spacing: 8
            Caption { text: "Road" }
            Repeater {
                model: ["Dry", "Wet", "Snow", "Ice"]
                Button {
                    required property int index
                    required property string modelData
                    implicitWidth: 52 // as compact as the selector, fits 1366 px windows
                    text: modelData
                    checkable: true
                    checked: App.surface === index
                    highlighted: checked
                    onClicked: App.surface = index
                }
            }
            Item { Layout.fillWidth: true }
            Chip {
                visible: root.v.absActive
                text: "ABS"
                tone: Theme.warn
            }
        }

        // --- automatic selector (the original sedan) ---
        RowLayout {
            visible: !App.manualTransmission
            Layout.fillWidth: true
            Layout.maximumWidth: column.width
            spacing: 8
            Caption { text: "Selector" }
            Repeater {
                model: App.reverseGear ? [0, 1, 2, 3] : [0, 2, 3]
                Button {
                    required property int modelData
                    text: ["P", "R", "N", "D"][modelData]; implicitWidth: 44
                    checkable: true; checked: App.selector === modelData; highlighted: checked
                    onClicked: App.selector = modelData
                }
            }
            Text {
                Layout.fillWidth: true; Layout.minimumWidth: 40
                horizontalAlignment: Text.AlignRight; elide: Text.ElideLeft
                text: "true speed " + root.v.speed.toFixed(1) + " km/h"
                color: Theme.textDim; font { family: Theme.mono; pixelSize: 11 }
            }
        }
        RowLayout {
            visible: App.manualTransmission
            Layout.fillWidth: true
            Caption { text: "Gear"; Layout.alignment: Qt.AlignTop; Layout.topMargin: 6 }
            Flow {
                Layout.fillWidth: true
                spacing: 4
                Repeater {
                    // Gear numbers: -1 R (if fitted), 0 N, then the profile's forward gears.
                    model: (App.reverseGear ? [-1, 0] : [0]).concat(
                        Array.from({length: App.gearCount}, (_, i) => i + 1))
                    // Not checkable: the highlight follows the gear the controller accepted, so a
                    // refused shift (clutch, reverse, sequential order) never shows as selected.
                    Button {
                        required property int modelData
                        readonly property bool engaged: App.manualGear === modelData
                        text: modelData < 0 ? "R" : modelData === 0 ? "N" : modelData
                        implicitWidth: 34
                        highlighted: engaged
                        // Sequential gearbox: only the positions one lever stroke away.
                        enabled: engaged || App.gearReachable(App.manualGear, modelData)
                        onClicked: App.manualGear = modelData
                        Accessible.name: (modelData < 0 ? "Reverse" : modelData === 0 ? "Neutral" : "Gear " + modelData)
                            + (engaged ? ", engaged" : "")
                    }
                }
            }
        }

        RowLayout {
            visible: App.manualTransmission
            Layout.fillWidth: true
            Layout.maximumWidth: column.width
            Caption { text: "Clutch" }
            Slider {
                Layout.fillWidth: true; from: 0; to: 100; value: App.clutch
                onMoved: App.clutch = value
                Accessible.name: "Clutch pulled percent"
            }
            Text { text: App.clutch.toFixed(0) + "% pulled"; color: Theme.textDim; font.pixelSize: 11 }
            Button { text: App.clutch >= 80 ? "Release" : "Pull"; onClicked: App.clutch = App.clutch >= 80 ? 0 : 100 }
        }
        Text {
            visible: App.manualTransmission
            Layout.fillWidth: true
            text: "Pull clutch to shift. Apply throttle, then release the clutch gradually to move; abrupt release can stall."
            wrapMode: Text.WordWrap; color: Theme.textDim; font.pixelSize: 11
        }
        Flow {
            visible: App.motorcycle
            Layout.fillWidth: true
            spacing: 4
            Switch { text: "Stand down"; checked: App.sideStand; onToggled: App.sideStand = checked }
            Switch { text: "Engine STOP"; checked: App.engineStop; onToggled: App.engineStop = checked }
            Switch { text: "Tipped over"; checked: App.tippedOver; onToggled: App.tippedOver = checked }
        }
        Text {
            visible: App.motorcycle
            Layout.fillWidth: true
            text: root.v.runAllowed ? "Interlocks: run permitted" : "Interlocks: engine inhibited — check stand, RUN switch and tip-over sensor"
            color: root.v.runAllowed ? Theme.ok : Theme.warn
            wrapMode: Text.WordWrap; font.pixelSize: 11
        }
        RowLayout {
            visible: App.motorcycle
            Layout.fillWidth: true
            Caption { text: "Rear brake" }
            Slider { Layout.fillWidth: true; from: 0; to: 100; value: App.rearBrake; onMoved: App.rearBrake = value }
            Text { text: App.rearBrake.toFixed(0) + "%"; color: Theme.textDim; font.pixelSize: 11 }
        }

        // --- pedals ---
        RowLayout {
            Layout.fillWidth: true
            Layout.maximumWidth: column.width
            spacing: 8
            Caption { text: App.motorcycle ? "Throttle grip" : "Accelerator" }
            Slider {
                id: throttle
                Layout.fillWidth: true
                from: 0; to: 100
                value: App.throttle
                onMoved: App.throttle = value
            }
            Text {
                text: App.throttle.toFixed(0) + " %"
                color: Theme.text
                font { family: Theme.mono; pixelSize: 12 }
                Layout.preferredWidth: 44
                horizontalAlignment: Text.AlignRight
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.maximumWidth: column.width
            spacing: 8
            Caption { text: App.motorcycle ? "Front brake" : "Brake" }
            Slider {
                Layout.fillWidth: true
                from: 0; to: 100
                value: App.brake
                onMoved: App.brake = value
            }
            Text {
                text: App.brake.toFixed(0) + " %"
                color: Theme.text
                font { family: Theme.mono; pixelSize: 12 }
                Layout.preferredWidth: 44
                horizontalAlignment: Text.AlignRight
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.maximumWidth: column.width
            spacing: 6
            Caption { text: ""; Layout.alignment: Qt.AlignTop }
            // Wraps onto a second line when the panel is narrow instead of running off the side.
            Flow {
                Layout.fillWidth: true
                spacing: 6
                Button { text: "Coast"; onClicked: { App.throttle = 0; App.brake = 0 } }
                Button { text: "Cruise 30 %"; onClicked: { App.brake = 0; App.throttle = 30 } }
                Button { text: "Full throttle"; onClicked: { App.brake = 0; App.throttle = 100 } }
                Button { text: "Stop"; onClicked: { App.throttle = 0; App.brake = 60 } }
            }
        }

        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }

        // --- lights ---
        RowLayout {
            Layout.fillWidth: true
            Layout.maximumWidth: column.width
            spacing: 8
            Caption { text: "Lights" }
            Repeater {
                model: ["Off", "Park", "Low"]
                Button {
                    required property int index
                    required property string modelData
                    text: modelData
                    implicitWidth: 56
                    checkable: true
                    checked: App.headlamps === index
                    highlighted: checked
                    onClicked: App.headlamps = index
                }
            }
            Button {
                text: "High"
                implicitWidth: 56
                checkable: true
                checked: App.highBeam
                highlighted: checked
                onClicked: App.highBeam = !App.highBeam
            }
            Item { Layout.fillWidth: true }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.maximumWidth: column.width
            spacing: 8
            Caption { text: "Signals" }
            Button {
                text: "◀ Left"
                checkable: true
                checked: App.turnLeft
                highlighted: checked
                onClicked: App.turnLeft = !App.turnLeft
            }
            Button {
                text: "Hazard"
                checkable: true
                checked: App.hazard
                highlighted: checked
                onClicked: App.hazard = !App.hazard
            }
            Button {
                text: "Right ▶"
                checkable: true
                checked: App.turnRight
                highlighted: checked
                onClicked: App.turnRight = !App.turnRight
            }
            Item { Layout.fillWidth: true }
        }

        // --- doors ---
        RowLayout {
            visible: !App.motorcycle
            Layout.fillWidth: true
            Layout.maximumWidth: column.width
            spacing: 8
            Caption { text: "Doors open"; Layout.alignment: Qt.AlignTop; Layout.topMargin: 6 }
            Flow {
                Layout.fillWidth: true
                spacing: 2
                Repeater {
                    model: ["FL", "FR", "RL", "RR"]
                    CheckBox {
                        required property int index
                        required property string modelData
                        text: modelData
                        checked: App.doors[index]
                        onToggled: App.setDoor(index, checked)
                        ToolTip.visible: hovered
                        ToolTip.delay: 500
                        ToolTip.text: ["Front left", "Front right", "Rear left", "Rear right"][index] + " door ajar"
                    }
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.maximumWidth: column.width
            spacing: 8
            visible: !App.motorcycle
            Caption { text: "" }
            Switch {
                text: "Central locking"
                checked: App.doorLock
                onToggled: App.doorLock = checked
            }
            Chip {
                text: root.v.locked ? "LOCKED" : "UNLOCKED"
                tone: root.v.locked ? Theme.accent : Theme.textDim
            }
            Item { Layout.fillWidth: true }
        }

    }
    }
}
