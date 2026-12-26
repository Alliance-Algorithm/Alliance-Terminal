import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "."

Item {
    id: root
    anchors.fill: parent
    z: 200

    ListModel {
        id: toastModel
    }

    function show(message, tone) {
        if (!message || message.length === 0) {
            return
        }
        while (toastModel.count >= 4) {
            toastModel.remove(0)
        }
        toastModel.append({
            "msg": message,
            "tone": tone || "info",
            "uid": Date.now() + Math.random()
        })
        pruneTimer.restart()
    }

    Timer {
        id: pruneTimer
        interval: 2800
        repeat: true
        onTriggered: {
            if (toastModel.count > 0) {
                toastModel.remove(0)
            }
            if (toastModel.count === 0) {
                stop()
            }
        }
    }

    Column {
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: Theme.space4
        spacing: Theme.space2

        Repeater {
            model: toastModel

            delegate: Rectangle {
                required property string msg
                required property string tone
                readonly property color stripeColor: tone === "error"
                                                     ? Theme.bad
                                                     : (tone === "success" ? Theme.good : Theme.accent)

                implicitWidth: Math.min(400, toastMsgLbl.implicitWidth + Theme.space4 * 2 + 6)
                implicitHeight: toastMsgLbl.implicitHeight + Theme.space3 + 6
                radius: Theme.radius
                color: Qt.rgba(0.09, 0.11, 0.15, 0.96)
                border.color: Theme.borderStrong
                border.width: 1
                clip: true

                // Crisp 3px left semantic accent bar
                Rectangle {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: 3
                    color: stripeColor
                }

                Label {
                    id: toastMsgLbl
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: Theme.space4
                    anchors.rightMargin: Theme.space4
                    text: msg
                    color: Theme.text
                    font.pixelSize: Theme.smallSize
                    wrapMode: Text.WordWrap
                }
            }
        }
    }
}
