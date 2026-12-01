pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import EcuDiagSim

// Settings: vehicle equipment, simulation start-up and display options.
// Equipment changes are collected and applied together, because they build a new vehicle.
Popup {
    id: root
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    anchors.centerIn: Overlay.overlay
    width: Math.min(860, (parent ? parent.width : 860) - 60)
    height: Math.min(760, (parent ? parent.height : 760) - 60)

    // Equipment ids switched on in the page, not applied yet.
    property var pending: []
    property bool confirmStop: false
    readonly property bool dirty: JSON.stringify(pending.slice().sort()) !== JSON.stringify(App.equipment.slice().sort())
    readonly property bool lessonRunning: App.scenarioState === "running"
    // What the car has now: the user's choice, plus what the last lesson fitted for its run.
    readonly property var lessonExtras: App.fitted.filter(id => App.equipment.indexOf(id) < 0)
    readonly property string fittedText: "Fitted: " + (App.equipment.length ? App.equipment.join(", ") : "base vehicle only")
        + (lessonExtras.length ? "  ·  for the lesson also: " + lessonExtras.join(", ") + " (until Reset)" : "")

    onAboutToShow: {
        pending = App.equipment.slice()
        confirmStop = false
    }

    function toggle(id, on) {
        const list = pending.filter(x => x !== id)
        if (on)
            list.push(id)
        pending = list
        confirmStop = false
    }
    function apply() {
        if (lessonRunning && !confirmStop) {
            confirmStop = true
            return
        }
        App.setEquipment(pending)
        confirmStop = false
    }

    Connections {
        target: App
        function onVehicleChanged() { root.pending = App.equipment.slice(); root.confirmStop = false }
    }
    Dialog {
        id: licenseDialog
        property string licenseText: ""
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        modal: true
        width: Math.min(640, root.width - 24)
        height: Math.min(460, root.height - 24)
        title: "License and attribution"
        standardButtons: Dialog.Close
        onClosed: licenseText = ""
        contentItem: ScrollView {
            TextArea {
                readOnly: true
                selectByMouse: true
                textFormat: TextEdit.PlainText
                wrapMode: TextEdit.Wrap
                text: licenseDialog.licenseText || "The verified license is unavailable or exceeds the 1 MB display limit."
            }
        }
    }
    Dialog {
        id: removeAddonDialog
        property string addonId: ""
        property string addonName: ""
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        modal: true
        width: Math.min(440, root.width - 24)
        title: "Remove add-on"
        standardButtons: Dialog.Yes | Dialog.No
        contentItem: Label {
            text: "Remove “" + removeAddonDialog.addonName + "” and its installed files?\nIf its vehicle is selected, the app returns to the original sedan."
            textFormat: Text.PlainText
            wrapMode: Text.WordWrap
        }
        onAccepted: App.removeAddon(addonId)
    }

    Overlay.modal: Rectangle {
        color: Qt.rgba(0.02, 0.03, 0.04, 0.62)
        Behavior on opacity { NumberAnimation { duration: 160 } }
    }
    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: App.reducedMotion ? 0 : 160; easing.type: Easing.OutCubic }
            NumberAnimation { property: "scale"; from: 0.97; to: 1; duration: App.reducedMotion ? 0 : 200; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; from: 1; to: 0; duration: App.reducedMotion ? 0 : 120; easing.type: Easing.InCubic }
    }

    background: Rectangle {
        color: Theme.panel
        border.color: Theme.border
        radius: 10
    }

    component SectionTitle: Text {
        color: Theme.textDim
        font { pixelSize: 11; bold: true; letterSpacing: 1.2 }
        Layout.topMargin: 6
    }

    component SettingRow: RowLayout {
        id: row
        property string label: ""
        property string hint: ""
        default property alias control: holder.data
        Layout.fillWidth: true
        spacing: 12
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            Text { text: row.label; color: Theme.text; font.pixelSize: 13 }
            Text {
                Layout.fillWidth: true
                visible: row.hint !== ""
                text: row.hint
                color: Theme.textDim
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
        }
        Item {
            id: holder
            implicitWidth: childrenRect.width
            implicitHeight: childrenRect.height
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // --- header ---
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 16
            Layout.bottomMargin: 10
            spacing: 10
            Text {
                text: "Settings"
                color: Theme.text
                font { pixelSize: 18; bold: true }
            }
            Item { Layout.fillWidth: true }
            ToolButton {
                text: "✕"
                onClicked: root.close()
                ToolTip.visible: hovered
                ToolTip.text: "Close (Esc)"
            }
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.border }

        ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true

            ColumnLayout {
                width: scroll.availableWidth - 32
                x: 16
                spacing: 10

                Item { implicitHeight: 6 }

                SectionTitle { text: "ADD-ONS · " + App.installedAddonCount + " INSTALLED" }
                Text {
                    Layout.fillWidth: true
                    text: "Install a vehicle add-on with its platform installer. Its vehicles, equipment options and lessons appear here automatically."
                    wrapMode: Text.WordWrap; color: Theme.textDim; font.pixelSize: 12
                }
                Repeater {
                    model: App.installedAddons
                    Rectangle {
                        required property var modelData
                        Layout.fillWidth: true
                        implicitHeight: addonColumn.implicitHeight + 24
                        radius: 8; color: Theme.inset; border.color: Theme.border
                        ColumnLayout {
                            id: addonColumn
                            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
                            spacing: 6
                            RowLayout {
                                Layout.fillWidth: true
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.name + " · " + modelData.version
                                    textFormat: Text.PlainText
                                    color: Theme.text; font.bold: true; wrapMode: Text.WordWrap
                                }
                                Button {
                                    text: "License"
                                    visible: modelData.active
                                    onClicked: {
                                        licenseDialog.licenseText = App.addonLicenseText(modelData.id)
                                        licenseDialog.open()
                                    }
                                    ToolTip.visible: hovered
                                    ToolTip.text: "Show the package's license and attribution"
                                }
                                Button {
                                    text: "Remove…"
                                    onClicked: {
                                        removeAddonDialog.addonId = modelData.id
                                        removeAddonDialog.addonName = modelData.name
                                        removeAddonDialog.open()
                                    }
                                }
                            }
                            Text {
                                Layout.fillWidth: true
                                text: modelData.active ? modelData.description + "\n" + modelData.publisher + " · " + modelData.license
                                    + " · " + modelData.vehicleCount + " vehicle(s)" : "Unavailable: " + modelData.error
                                textFormat: Text.PlainText
                                wrapMode: Text.WordWrap; color: Theme.textDim; font.pixelSize: 12
                            }
                        }
                    }
                }
                Text {
                    visible: App.installedAddons.length === 0
                    text: "No add-ons installed. The original sedan is included with the app."
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap; color: Theme.textDim; font.pixelSize: 12
                }
                Button { text: "Refresh add-ons"; onClicked: App.refreshAddons() }

                SectionTitle { text: "VEHICLE MODEL" }
                VehicleChooser { Layout.fillWidth: true }
                Text {
                    Layout.fillWidth: true
                    text: App.motorcycle ? "General motorcycle training with two-wheel ABS and rider interlocks. Diagnostic addresses, codes and geometry annotations are illustrative training data."
                        : App.manualTransmission ? "Manual gearbox and clutch training. Diagnostic systems and codes are illustrative training data."
                        : "The original sedan, automatic transmission and existing diagnostic systems."
                    wrapMode: Text.WordWrap; color: Theme.textDim; font.pixelSize: 12
                }
                Text {
                    visible: App.vehicleId !== "sedan"
                    Layout.fillWidth: true
                    text: "This vehicle is supplied by an installed add-on. Its model and license are separate from the public application's built-in vehicle."
                    wrapMode: Text.WordWrap; color: Theme.textDim; font.pixelSize: 11
                }
                // --- vehicle equipment ---
                SectionTitle { text: "VEHICLE EQUIPMENT" }
                Text {
                    Layout.fillWidth: true
                    text: "Optional systems fitted to this vehicle. Each one brings its own sensors, control unit functions, "
                          + "cluster lamps, fault targets and lessons. Applying a change builds a new vehicle: faults, "
                          + "fault memories and the trace start from scratch. A lesson fits what it needs by itself."
                    color: Theme.textDim
                    font.pixelSize: 12
                    wrapMode: Text.WordWrap
                }

                GridLayout {
                    Layout.fillWidth: true
                    columns: scroll.availableWidth > 700 ? 2 : 1
                    columnSpacing: 10
                    rowSpacing: 10
                    Repeater {
                        model: App.equipmentCatalog
                        Rectangle {
                            id: card
                            required property var modelData
                            readonly property bool on: root.pending.indexOf(modelData.id) >= 0
                            readonly property bool available: modelData.implemented
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            Layout.alignment: Qt.AlignTop
                            implicitHeight: cardColumn.implicitHeight + 24
                            radius: 8
                            color: on ? Qt.rgba(0.29, 0.66, 1, 0.08) : Theme.inset
                            border.color: on ? Theme.accent : (cardHover.hovered && available ? "#3c4452" : Theme.border)
                            opacity: available ? 1 : 0.62
                            Behavior on color { ColorAnimation { duration: 140 } }
                            Behavior on border.color { ColorAnimation { duration: 140 } }
                            HoverHandler { id: cardHover }

                            ColumnLayout {
                                id: cardColumn
                                anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
                                spacing: 6
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    Text {
                                        Layout.fillWidth: true
                                        text: card.modelData.name
                                        color: Theme.text
                                        font { pixelSize: 14; bold: true }
                                        elide: Text.ElideRight
                                    }
                                    Chip {
                                        visible: !card.available
                                        text: "IN DEVELOPMENT"
                                        tone: Theme.violet
                                    }
                                    Switch {
                                        enabled: card.available
                                        checked: card.on
                                        onToggled: root.toggle(card.modelData.id, checked)
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: card.modelData.description
                                    color: Theme.textDim
                                    font.pixelSize: 11
                                    wrapMode: Text.WordWrap
                                }
                                Flow {
                                    Layout.fillWidth: true
                                    spacing: 4
                                    Repeater {
                                        model: card.modelData.adds
                                        Chip {
                                            required property string modelData
                                            text: modelData
                                            tone: card.on ? Theme.accent : Theme.textDim
                                        }
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: card.modelData.lessons.length > 0
                                    text: "Lessons: " + card.modelData.lessons.join(" · ")
                                    textFormat: Text.PlainText // add-on lesson names, shown as written
                                    color: Theme.textDim
                                    font.pixelSize: 11
                                    wrapMode: Text.WordWrap
                                }
                            }
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Text {
                        Layout.fillWidth: true
                        text: root.confirmStop ? "A lesson is running. Applying stops it and resets the vehicle."
                            : root.dirty ? "Not applied yet." : root.fittedText
                        color: root.confirmStop ? Theme.warn : Theme.textDim
                        font.pixelSize: 12
                        wrapMode: Text.WordWrap
                    }
                    Button {
                        visible: root.dirty
                        text: "Discard"
                        flat: true
                        onClicked: { root.pending = App.equipment.slice(); root.confirmStop = false }
                    }
                    Button {
                        enabled: root.dirty
                        highlighted: true
                        text: root.confirmStop ? "Stop lesson and apply" : "Apply — new vehicle"
                        onClicked: root.apply()
                    }
                }

                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.border; Layout.topMargin: 6 }

                // --- simulation ---
                SectionTitle { text: "SIMULATION" }
                SettingRow {
                    label: "Start the simulation when the app opens"
                    hint: "Off: the app opens paused at 0 s and nothing happens on the bus until you press Run (or Space). "
                          + "Lessons and --scenario always start by themselves."
                    Switch {
                        checked: App.startOnLaunch
                        onToggled: App.startOnLaunch = checked
                    }
                }
                SettingRow {
                    label: "Speed at start"
                    hint: "Simulation speed factor the app opens with. --speed on the command line overrides it."
                    ComboBox {
                        id: speedBox
                        readonly property var speeds: [0.25, 0.5, 1, 2, 5, 10]
                        implicitWidth: 96
                        model: speeds.map(s => s + "×")
                        currentIndex: Math.max(0, speeds.indexOf(App.defaultSpeed))
                        onActivated: index => App.defaultSpeed = speeds[index]
                    }
                }

                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.border; Layout.topMargin: 6 }

                // --- display ---
                SectionTitle { text: "DISPLAY" }
                SettingRow {
                    label: "Reduce motion"
                    hint: "Stops the decorative animations (frames travelling on the bus, exhaust, pulsing fault markers, "
                          + "gauge sweep). Lamps, needles and doors still change state."
                    Switch {
                        checked: App.reducedMotion
                        onToggled: App.reducedMotion = checked
                    }
                }

                Item { implicitHeight: 12 }
            }
        }
    }
}
