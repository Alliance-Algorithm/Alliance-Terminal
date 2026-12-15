import QtQuick
import "."

Window {
    id: root
    width: 460
    height: 660
    minimumWidth: 420
    minimumHeight: 560
    visible: app.healthWindowVisible
    color: Theme.background
    title: qsTr("Alliance Terminal - 状态")

    onClosing: function(close) {
        close.accepted = false
        app.healthWindowVisible = false
    }

    HealthPanel {
        anchors.fill: parent
        anchors.margins: 16
        health: app.health
        record: app.record
    }
}
