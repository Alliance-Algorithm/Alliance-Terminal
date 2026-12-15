import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "."

Window {
    id: root
    width: 520
    height: 420
    minimumWidth: 460
    minimumHeight: 360
    visible: app.settingsWindowVisible
    color: Theme.background
    title: qsTr("Alliance Terminal - 设置")

    onClosing: function(close) {
        close.accepted = false
        app.settingsWindowVisible = false
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 20
        spacing: Theme.spacing

        Label {
            text: qsTr("当前配置")
            color: Theme.text
            font.pixelSize: Theme.titleSize
            font.bold: true
        }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 20
            rowSpacing: 10

            Label { text: qsTr("clientID"); color: Theme.muted }
            Label {
                text: app.clientId.length > 0 ? app.clientId : "—"
                color: Theme.text
                Layout.fillWidth: true
            }

            Label { text: qsTr("协议版本"); color: Theme.muted }
            Label {
                text: app.protocolRev.length > 0 ? app.protocolRev : "—"
                color: Theme.text
                Layout.fillWidth: true
            }

            Label { text: qsTr("能力位"); color: Theme.muted }
            Label { text: app.capabilitiesText; color: Theme.text; Layout.fillWidth: true }

            Label { text: qsTr("UI socket"); color: Theme.muted }
            Label {
                text: app.socketPath
                color: Theme.text
                elide: Text.ElideMiddle
                Layout.fillWidth: true
            }

            Label { text: qsTr("UI 目录"); color: Theme.muted }
            Label {
                text: app.uiDir
                color: Theme.text
                elide: Text.ElideMiddle
                Layout.fillWidth: true
            }

            Label { text: qsTr("前端版本"); color: Theme.muted }
            Label { text: app.appVersion; color: Theme.text; Layout.fillWidth: true }

            Label { text: qsTr("托盘"); color: Theme.muted }
            Label {
                text: app.trayAvailable ? qsTr("可用") : qsTr("不可用")
                color: app.trayAvailable ? Theme.good : Theme.warn
                Layout.fillWidth: true
            }
        }

        Label {
            Layout.fillWidth: true
            Layout.topMargin: 12
            text: qsTr("当前只读。clientID 修改、主题与更多设置项将在后续前端批次提供。")
            color: Theme.muted
            wrapMode: Text.WordWrap
        }

        Item { Layout.fillHeight: true }
    }
}
