import QtQuick
import QtQuick.Controls
import EcuDiagSim

ComboBox {
    id: root
    objectName: "vehicleChooser"
    implicitWidth: 200
    model: App.vehicleCatalog
    textRole: "name"
    valueRole: "id"
    currentIndex: model.findIndex(v => v.id === App.vehicleId)
    onActivated: index => App.vehicleId = model[index].id
    // Add-on vehicle names are shown exactly as written: never interpreted as rich text.
    delegate: ItemDelegate {
        id: entry
        required property var modelData
        required property int index
        width: ListView.view ? ListView.view.width : root.width
        highlighted: root.highlightedIndex === index
        contentItem: Text {
            text: entry.modelData.name
            textFormat: Text.PlainText
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
            color: entry.highlighted ? entry.palette.highlightedText : entry.palette.text
            font: entry.font
        }
        Accessible.name: entry.modelData.name
    }
    ToolTip.visible: hovered
    ToolTip.delay: 500
    ToolTip.text: "Choose a vehicle. Switching starts a fresh simulation and pauses it."
    Accessible.name: "Vehicle model"
}
