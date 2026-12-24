import QtQuick
import QtQuick.Controls
import QtQuick.Window

ApplicationWindow {
    id: root
    width: 720
    height: 420
    visible: true
    title: qsTr("Alliance-Terminal GUI Smoke")
    color: "#111820"

    Component.onCompleted: console.log("gui-smoke window ready")

    Column {
        anchors.centerIn: parent
        spacing: 18

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("Alliance-Terminal GUI Smoke")
            color: "#e8f0f8"
            font.pixelSize: 28
            font.bold: true
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("Qt6 Quick window is running properly.")
            color: "#9fb3c8"
            font.pixelSize: 16
        }

        Button {
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("Close")
            onClicked: Qt.quit()
        }
    }
}
