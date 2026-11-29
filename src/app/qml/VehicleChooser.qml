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
    currentIndex: model.findIndex(v => v.id === App.vehicleProfile)
    onActivated: index => App.vehicleProfile = model[index].id
    ToolTip.visible: hovered
    ToolTip.delay: 500
    ToolTip.text: "Choose a vehicle. Switching starts a fresh simulation and pauses it."
    Accessible.name: "Vehicle model"
}
