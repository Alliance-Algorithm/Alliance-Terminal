import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "."

ColumnLayout {
    id: root
    property var health: ({})
    property var record: ({})

    spacing: Theme.spacing

    function text(value) {
        return value === undefined || value === null ? "—" : String(value)
    }

    Label {
        text: qsTr("健康度")
        color: Theme.text
        font.pixelSize: Theme.titleSize
        font.bold: true
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: grid.implicitHeight + 24
        color: Theme.panel
        radius: Theme.radius
        border.color: Theme.panelBorder

        GridLayout {
            id: grid
            anchors.fill: parent
            anchors.margins: 12
            columns: 2
            columnSpacing: 20
            rowSpacing: 8

            Label { text: qsTr("IPC"); color: Theme.muted }
            Label {
                text: root.health.ipcConnected === true ? qsTr("已连接") : qsTr("未连接")
                color: root.health.ipcConnected === true ? Theme.good : Theme.bad
                Layout.fillWidth: true
            }

            Label { text: qsTr("MQTT"); color: Theme.muted }
            Label {
                text: root.health.mqttConnected === true ? qsTr("已连接") : qsTr("未连接")
                color: root.health.mqttConnected === true ? Theme.good : Theme.bad
                Layout.fillWidth: true
            }

            Label { text: qsTr("丢弃总数"); color: Theme.muted }
            Label { text: root.text(root.health.droppedTotal); color: Theme.text; Layout.fillWidth: true }

            Label { text: qsTr("UI 队列"); color: Theme.muted }
            Label { text: root.text(root.health.uiQueueDepth); color: Theme.text; Layout.fillWidth: true }

            Label { text: qsTr("MQTT 阻塞"); color: Theme.muted }
            Label {
                text: root.health.mqttBlockedMs === undefined ? "—" : root.health.mqttBlockedMs + " ms"
                color: Theme.text
                Layout.fillWidth: true
            }

            Label { text: qsTr("延迟 p50/p99"); color: Theme.muted }
            Label {
                text: (root.health.latencyP50Us === undefined ? "—" : root.health.latencyP50Us)
                    + " / "
                    + (root.health.latencyP99Us === undefined ? "—" : root.health.latencyP99Us)
                    + " µs"
                color: Theme.text
                Layout.fillWidth: true
            }

            Label { text: qsTr("最后数据年龄"); color: Theme.muted }
            Label {
                text: root.health.lastDataAgeMs === undefined
                    ? "—" : root.health.lastDataAgeMs + " ms"
                color: Theme.text
                Layout.fillWidth: true
            }

            Label { text: qsTr("IPC 缺口 / 重连"); color: Theme.muted }
            Label {
                text: root.text(root.health.ipcRxGaps) + " / " + root.text(root.health.ipcReconnects)
                color: Theme.text
                Layout.fillWidth: true
            }

            Label { text: qsTr("MQTT 重连"); color: Theme.muted }
            Label { text: root.text(root.health.mqttReconnects); color: Theme.text; Layout.fillWidth: true }

            Label { text: qsTr("录制队列"); color: Theme.muted }
            Label { text: root.text(root.health.recordQueueDepth); color: Theme.text; Layout.fillWidth: true }

            Label { text: qsTr("录制丢弃"); color: Theme.muted }
            Label { text: root.text(root.health.recordDropped); color: Theme.text; Layout.fillWidth: true }

            Label { text: qsTr("UI 发送丢弃"); color: Theme.muted }
            Label { text: root.text(root.health.uiTxDropped); color: Theme.text; Layout.fillWidth: true }
        }
    }

    Label {
        text: qsTr("录制")
        color: Theme.text
        font.pixelSize: Theme.titleSize
        font.bold: true
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: recordGrid.implicitHeight + 24
        color: Theme.panel
        radius: Theme.radius
        border.color: Theme.panelBorder

        GridLayout {
            id: recordGrid
            anchors.fill: parent
            anchors.margins: 12
            columns: 2
            columnSpacing: 20
            rowSpacing: 8

            Label { text: qsTr("状态"); color: Theme.muted }
            Label {
                text: root.record.active === true ? qsTr("录制中") : qsTr("未录制")
                color: root.record.active === true ? Theme.bad : Theme.muted
                Layout.fillWidth: true
            }

            Label { text: qsTr("会话目录"); color: Theme.muted }
            Label {
                text: root.text(root.record.sessionDir)
                color: Theme.text
                elide: Text.ElideMiddle
                Layout.fillWidth: true
            }

            Label { text: qsTr("错误码"); color: Theme.muted }
            Label { text: root.text(root.record.error); color: Theme.text; Layout.fillWidth: true }
        }
    }
}
