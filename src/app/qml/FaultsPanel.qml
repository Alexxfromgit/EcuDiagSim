import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import EcuDiagSim

Panel {
    id: root

    property int selectedIndex: 0
    readonly property var targets: App.faultTargets
    readonly property var target: targets[selectedIndex] ?? null
    // Read once: each read through target goes back to App.faultTargets.
    readonly property string targetId: target ? target.id : ""
    readonly property var liveSensor: {
        const id = root.targetId
        if (id === "")
            return null
        for (const s of App.sensors)
            if (s.id === id)
                return s
        return null
    }
    // Only the selected branch: the whole circuit (App.electrical) is far too large to rebuild per frame.
    readonly property var liveCircuit: {
        const id = root.targetId
        if (id === "" || App.simTime < 0) // simTime: re-read on every frame
            return null
        return App.electricalBranch(id) ?? null // undefined for a target that is not a circuit branch
    }
    readonly property string selectedType: typeBox.currentValue ?? ""
    readonly property bool needsP1: ["stuck", "offset", "gain", "noise", "intermittent", "misfire", "leak", "resistance"].indexOf(selectedType) >= 0
    readonly property bool needsP2: selectedType === "intermittent"

    function selectTarget(id) {
        for (let i = 0; i < targets.length; ++i) {
            if (targets[i].id === id) {
                selectedIndex = i
                list.positionViewAtIndex(i, ListView.Contain)
                return
            }
        }
    }
    function isActive(id) {
        for (const f of App.activeFaults)
            if (f.targetId === id)
                return true
        return false
    }

    // Side by side when there is room, otherwise the component list goes on top.
    readonly property bool stacked: width < 560

    GridLayout {
        anchors.fill: parent
        columns: root.stacked ? 1 : 2
        columnSpacing: 12
        rowSpacing: 10

        // --- what can break ---
        ColumnLayout {
            Layout.preferredWidth: root.stacked ? -1 : Math.min(280, root.width * 0.42)
            Layout.maximumWidth: root.stacked ? Number.POSITIVE_INFINITY : 280
            Layout.fillWidth: root.stacked
            Layout.fillHeight: true
            Layout.preferredHeight: root.stacked ? root.height * 0.36 : -1
            Layout.maximumHeight: root.stacked ? root.height * 0.36 : Number.POSITIVE_INFINITY
            spacing: 6
            Text { text: "1 · PICK A COMPONENT"; color: Theme.textDim; font { pixelSize: 11; bold: true; letterSpacing: 1 } }
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: Theme.inset
                border.color: Theme.border
                radius: 4
                ListView {
                    id: list
                    anchors.fill: parent
                    anchors.margins: 1
                    clip: true
                    model: root.targets
                    currentIndex: root.selectedIndex
                    section.property: "kind"
                    section.delegate: Rectangle {
                        required property string section
                        width: ListView.view.width
                        height: 22
                        color: Theme.panelAlt
                        Text {
                            anchors { verticalCenter: parent.verticalCenter; left: parent.left; leftMargin: 8 }
                            text: parent.section.toUpperCase()
                            color: Theme.textDim
                            font { pixelSize: 10; bold: true; letterSpacing: 1 }
                        }
                    }
                    delegate: Rectangle {
                        id: row
                        required property int index
                        required property var modelData
                        readonly property bool active: App.activeFaults.length >= 0 && root.isActive(modelData.id)
                        width: ListView.view.width
                        height: 26
                        color: index === root.selectedIndex ? Qt.rgba(0.29, 0.66, 1, 0.22) : (rowArea.containsMouse ? Theme.panelAlt : "transparent")
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 8
                            anchors.rightMargin: 8
                            spacing: 6
                            Rectangle {
                                width: 8; height: 8; radius: 4
                                color: row.active ? Theme.error : Theme.off
                            }
                            Text {
                                textFormat: Text.PlainText
                                text: row.modelData.name
                                color: row.active ? Theme.error : Theme.text
                                font.pixelSize: 12
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            Text {
                                text: row.modelData.ecu
                                color: Theme.textDim
                                font { pixelSize: 10; bold: true }
                            }
                        }
                        MouseArea {
                            id: rowArea
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: root.selectedIndex = row.index
                        }
                    }
                    ScrollBar.vertical: ScrollBar {}
                }
            }
        }

        // --- how it breaks --- (scrolls when the window is too short for everything)
        Flickable {
            id: detail
            readonly property bool overflows: contentHeight > height + 1
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: detailColumn.height
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: detail.overflows ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded }

        ColumnLayout {
            id: detailColumn
            width: detail.width - (detail.overflows ? 12 : 0)
            height: Math.max(implicitHeight, detail.height)
            spacing: 8

            Text { text: "2 · CHOOSE THE FAULT"; color: Theme.textDim; font { pixelSize: 11; bold: true; letterSpacing: 1 } }
            Text {
                textFormat: Text.PlainText
                text: root.target ? root.target.name : ""
                color: Theme.text
                font { pixelSize: 16; bold: true }
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Text {
                Layout.fillWidth: true
                elide: Text.ElideRight
                visible: root.liveSensor !== null
                text: root.liveSensor
                      ? "real " + root.liveSensor.trueValue.toFixed(1) + " " + root.liveSensor.unit
                        + "    measured " + root.liveSensor.value.toFixed(1) + " " + root.liveSensor.unit
                        + (root.liveSensor.digital ? "" : "    pin " + root.liveSensor.voltage.toFixed(2) + " V")
                      : ""
                color: Theme.textDim
                font { family: Theme.mono; pixelSize: 12 }
            }

            Text {
                visible: root.liveCircuit !== null
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: root.liveCircuit && root.liveCircuit.faulted ? Theme.warn : Theme.textDim
                font { family: Theme.mono; pixelSize: 12 }
                text: root.liveCircuit ? (root.liveCircuit.blown ? "FUSE OPEN  ·  " : "")
                    + (root.liveCircuit.known ? "drop " + root.liveCircuit.dropV.toFixed(3) + " V" : "Floating / no voltage reference")
                    + "  ·  current " + root.liveCircuit.currentA.toFixed(3) + " A" : ""
            }
            Text {
                visible: root.liveCircuit !== null
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.textDim
                font.pixelSize: 11
                textFormat: Text.PlainText
                text: root.liveCircuit ? root.liveCircuit.evidence.locator + "\n" + root.liveCircuit.evidence.note : ""
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                ComboBox {
                    id: typeBox
                    Layout.preferredWidth: 220
                    Layout.fillWidth: true
                    Layout.minimumWidth: 120
                    Layout.maximumWidth: 220
                    model: root.target ? root.target.types : []
                    textRole: "label"
                    valueRole: "id"
                }
                TextField {
                    id: p1
                    visible: root.needsP1
                    Layout.preferredWidth: 90
                    placeholderText: root.selectedType === "intermittent" ? "period ms"
                                   : root.selectedType === "misfire" ? "cylinder 1–4"
                                   : root.selectedType === "resistance" ? "ohms"
                                   : root.selectedType === "leak" ? (App.motorcycle ? "1 front / 2 rear" : "tyre 1–4") : "value"
                    validator: DoubleValidator {}
                    selectByMouse: true
                }
                TextField {
                    id: p2
                    visible: root.needsP2
                    Layout.preferredWidth: 80
                    placeholderText: "open %"
                    validator: DoubleValidator {}
                    selectByMouse: true
                }
                Item { Layout.fillWidth: true }
            }
            Text {
                text: root.target ? App.faultHint(root.target.id, root.selectedType) : ""
                color: Theme.textDim
                font.pixelSize: 12
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            RowLayout {
                spacing: 8
                Button {
                    text: "Inject fault"
                    highlighted: true
                    enabled: root.target !== null && root.selectedType !== ""
                    onClicked: App.injectFault(root.target.id, root.selectedType, root.needsP1 ? p1.text : "", root.needsP2 ? p2.text : "")
                }
                Button {
                    text: "Repair"
                    enabled: root.target !== null && App.activeFaults.length >= 0 && root.isActive(root.target.id)
                    onClicked: App.clearFault(root.target.id)
                }
                Item { Layout.fillWidth: true }
            }

            Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border; Layout.topMargin: 6 }

            RowLayout {
                Layout.fillWidth: true
                Text {
                    elide: Text.ElideRight
                    text: "ACTIVE FAULTS  ·  " + App.activeFaults.length
                    color: Theme.textDim
                    font { pixelSize: 11; bold: true; letterSpacing: 1 }
                    Layout.fillWidth: true
                }
                Button {
                    text: "Repair all"
                    enabled: App.activeFaults.length > 0
                    onClicked: App.clearAllFaults()
                }
            }
            ListView {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(contentHeight, 180)
                clip: true
                spacing: 4
                model: App.activeFaults
                delegate: Rectangle {
                    id: fault
                    required property var modelData
                    width: ListView.view.width
                    height: 32
                    radius: 4
                    color: Qt.rgba(1, 0.3, 0.37, 0.10)
                    border.color: Qt.rgba(1, 0.3, 0.37, 0.5)
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 4
                        Text {
                            textFormat: Text.PlainText
                            text: fault.modelData.target
                            color: Theme.text
                            font.pixelSize: 12
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                        Chip {
                            text: fault.modelData.type + (fault.modelData.detail !== "" ? "  " + fault.modelData.detail : "")
                            tone: Theme.error
                        }
                        ToolButton {
                            text: "✕"
                            onClicked: App.clearFault(fault.modelData.targetId)
                            ToolTip.visible: hovered
                            ToolTip.text: "Repair"
                        }
                    }
                }
            }
            Text {
                visible: App.activeFaults.length === 0
                text: "The vehicle is healthy. Start the engine, pick a component and break it — then watch the CAN trace, the cluster lamps and the fault memories."
                color: Theme.textDim
                font.pixelSize: 12
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }

            Item { Layout.fillHeight: true }

            ColumnLayout {
                visible: App.electricalFitted
                Layout.fillWidth: true
                Text {
                    objectName: "electricalBatteryState"
                    readonly property var battery: App.electricalBattery
                    visible: typeof battery.soc === "number"
                    text: visible ? "BATTERY  " + (typeof battery.terminalV === "number" ? battery.terminalV.toFixed(2) + " V" : "— V")
                                    + "  ·  " + Math.round(battery.soc * 100) + " % charged  ·  "
                                    + (typeof battery.currentA !== "number" ? "current unavailable"
                                       : battery.currentA < -0.05 ? "charging " + (-battery.currentA).toFixed(1) + " A"
                                       : battery.currentA > 0.05 ? "discharging " + battery.currentA.toFixed(1) + " A" : "no current")
                                  : ""
                    color: Theme.text; font { family: Theme.mono; pixelSize: 12 }
                    wrapMode: Text.WordWrap; Layout.fillWidth: true
                }
                Text {
                    readonly property var battery: App.electricalBattery
                    visible: battery.restV !== undefined
                    text: visible ? "Rest " + battery.restV.toFixed(2) + " V. Capacity, internal resistance and charge acceptance are estimates." : ""
                    color: Theme.textDim; font.pixelSize: 11; wrapMode: Text.WordWrap; Layout.fillWidth: true
                }
                Text { text: "VIRTUAL VOLTMETER"; color: Theme.textDim; font { pixelSize: 11; bold: true; letterSpacing: 1 } }
                ComboBox {
                    id: positiveProbe; objectName: "electricalPositiveProbe"; Layout.fillWidth: true; model: App.electricalNodes; textRole: "name"; valueRole: "id"
                    onModelChanged: currentIndex = App.electricalNodes.findIndex(n => n.id === "battery")
                }
                ComboBox {
                    id: negativeProbe; objectName: "electricalNegativeProbe"; Layout.fillWidth: true; model: App.electricalNodes; textRole: "name"; valueRole: "id"
                    onModelChanged: currentIndex = App.electricalNodes.findIndex(n => n.id === "ground")
                }
                Text {
                    objectName: "electricalVoltageReading"
                    readonly property var reading: {
                        const revision = App.simTime
                        return App.measureVoltage(positiveProbe.currentValue || "", negativeProbe.currentValue || "")
                    }
                    text: reading.known ? reading.volts.toFixed(3) + " V" : "Floating / no voltage reference"
                    color: Theme.accent; font { family: Theme.mono; pixelSize: 15 }
                }
                Text { text: "Positive probe minus negative probe. Current and voltage drop use estimated DC load resistances."; color: Theme.textDim; font.pixelSize: 11; wrapMode: Text.WordWrap; Layout.fillWidth: true }
            }

            // --- state of the control units ---
            Text { text: "CONTROL UNITS"; color: Theme.textDim; font { pixelSize: 11; bold: true; letterSpacing: 1 } }
            Flow {
                id: ecuFlow
                // as many equal columns as fit, cards stretch to fill the row
                readonly property int columns: Math.max(1, Math.min(5, Math.floor((width + spacing) / (136 + spacing))))
                readonly property real cardWidth: (width - spacing * (columns - 1)) / columns
                Layout.fillWidth: true
                spacing: 6
                Repeater {
                    model: App.ecus
                    Rectangle {
                        id: ecuCard
                        required property var modelData
                        readonly property color tone: Theme.ecuColor(modelData.state)
                        width: ecuFlow.cardWidth; height: 44
                        radius: 4
                        color: Theme.inset
                        border.color: Qt.rgba(tone.r, tone.g, tone.b, 0.7)
                        Column {
                            anchors { fill: parent; margins: 6 }
                            spacing: 2
                            Row {
                                spacing: 6
                                Rectangle { width: 8; height: 8; radius: 4; color: ecuCard.tone; anchors.verticalCenter: parent.verticalCenter }
                                Text { text: ecuCard.modelData.name; color: Theme.text; font { pixelSize: 12; bold: true } }
                                Text {
                                    visible: ecuCard.modelData.dtcCount > 0
                                    text: ecuCard.modelData.dtcCount + " DTC"
                                    color: Theme.warn
                                    font { pixelSize: 11; bold: true }
                                }
                            }
                            Text {
                                width: parent.width
                                text: Theme.ecuStateText(ecuCard.modelData.state)
                                color: Theme.textDim
                                font.pixelSize: 10
                                elide: Text.ElideRight
                            }
                        }
                    }
                }
            }
        }
        }
    }
}
