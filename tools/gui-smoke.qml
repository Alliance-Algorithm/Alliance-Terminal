import QtQuick
import QtQuick.Controls
import QtQuick.Window

ApplicationWindow {
    id: root
    width: 720
    height: 420
    visible: true
    title: qsTr("Teleop GUI smoke")
    color: "#111820"

    Component.onCompleted: console.log("gui-smoke window ready")

    Column {
        anchors.centerIn: parent
        spacing: 18

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("Teleop GUI smoke")
            color: "#e8f0f8"
            font.pixelSize: 30
            font.bold: true
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("Qt Quick window is running inside the container.")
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
