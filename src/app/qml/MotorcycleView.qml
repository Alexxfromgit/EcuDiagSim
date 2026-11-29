pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import EcuDiagSim

Panel {
    id: root
    title: "Motorcycle"
    subtitle: "two wheels · engine · rider interlocks"
    signal targetPicked(string id)
    signal ecuPicked(int index)
    ColumnLayout {
        anchors.fill: parent
        spacing: 6
        Text { Layout.fillWidth: true; text: App.vehicleName; textFormat: Text.PlainText; color: Theme.text; font.bold: true; wrapMode: Text.WordWrap }
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 140
            Rectangle { anchors.centerIn: parent; width: 44; height: 100; radius: 20; color: "#b63943"; border.color: Theme.border }
            Rectangle { anchors.horizontalCenter: parent.horizontalCenter; y: 0; width: 13; height: 29; radius: 6; color: "#20252d"; border.color: Theme.textDim }
            Rectangle { anchors.horizontalCenter: parent.horizontalCenter; y: 111; width: 17; height: 29; radius: 6; color: "#20252d"; border.color: Theme.textDim }
            Rectangle { anchors.horizontalCenter: parent.horizontalCenter; y: 36; width: 76; height: 6; radius: 3; color: Theme.textDim }
            Rectangle { anchors.horizontalCenter: parent.horizontalCenter; y: 70; width: 26; height: 44; radius: 8; color: "#19202a" }
            Text { x: 8; y: 10; text: "FRONT"; color: Theme.textDim; font.pixelSize: 10 }
            Text { x: 8; y: 116; text: "REAR"; color: Theme.textDim; font.pixelSize: 10 }
        }
        Text {
            Layout.fillWidth: true
            text: App.vehicle.runAllowed ? "Run interlocks satisfied" : "Engine inhibited by rider interlocks"
            color: App.vehicle.runAllowed ? Theme.ok : Theme.warn
            wrapMode: Text.WordWrap; font.pixelSize: 11
        }
        ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                width: scroll.availableWidth
                spacing: 4
                Repeater {
                    model: App.faultTargets
                    Button {
                        required property var modelData
                        Layout.fillWidth: true
                        text: modelData.name
                        highlighted: App.activeFaults.some(f => f.targetId === modelData.id)
                        onClicked: root.targetPicked(modelData.id)
                    }
                }
                Repeater {
                    model: App.ecus
                    Button {
                        required property var modelData
                        visible: modelData.diagIndex >= 0
                        Layout.fillWidth: true
                        text: "Scan " + modelData.name
                        onClicked: root.ecuPicked(modelData.diagIndex)
                    }
                }
            }
        }
    }
}
