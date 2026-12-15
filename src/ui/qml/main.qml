import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import "."

ApplicationWindow {
    id: root
    width: 1120
    height: 720
    minimumWidth: 900
    minimumHeight: 560
    visible: true
    title: qsTr("Alliance Terminal")
    color: Theme.background

    readonly property bool ipcOn: app.health.ipcConnected === true
    readonly property bool mqttOn: app.health.mqttConnected === true
    readonly property color linkTone: app.linkState === "active"
                                      ? Theme.good
                                      : app.linkState === "fatal" ? Theme.bad : Theme.warn

    onClosing: function(close) {
        close.accepted = false
        app.hideMainWindow()
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: Theme.spacing

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing

            Label {
                text: qsTr("Alliance Terminal")
                color: Theme.text
                font.pixelSize: 22
                font.bold: true
            }
            Label {
                text: qsTr("LIVE")
                color: Theme.good
                font.pixelSize: Theme.smallSize
                font.bold: true
            }
            Item { Layout.fillWidth: true }

            Pill { label: qsTr("LINK"); value: app.linkState; tone: root.linkTone }
            Pill {
                label: qsTr("IPC")
                value: root.ipcOn ? qsTr("已连接") : qsTr("未连接")
                tone: root.ipcOn ? Theme.good : Theme.bad
            }
            Pill {
                label: qsTr("MQTT")
                value: root.mqttOn ? qsTr("已连接") : qsTr("未连接")
                tone: root.mqttOn ? Theme.good : Theme.bad
            }
            Pill {
                label: qsTr("REC")
                value: app.recordActive ? qsTr("录制中") : qsTr("未录制")
                tone: app.recordActive ? Theme.bad : Theme.muted
            }
            Pill {
                label: qsTr("ID")
                value: app.clientId.length > 0 ? app.clientId : "—"
                tone: Theme.accent
            }
        }

        Rectangle {
            Layout.fillWidth: true
            visible: app.runtimeMessage.length > 0
                     || (app.linkState !== "active" && app.linkError.length > 0)
            implicitHeight: message.implicitHeight + 18
            radius: Theme.radius
            color: "#2a1d1d"
            border.color: Theme.bad

            Label {
                id: message
                anchors.fill: parent
                anchors.margins: 9
                text: app.runtimeMessage.length > 0
                      ? app.runtimeMessage
                      : qsTr("等待 teleop-node：%1").arg(app.linkError)
                color: "#ffb4b4"
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.bodySize
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.spacing

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 420
                color: Theme.panel
                radius: Theme.radius
                border.color: Theme.panelBorder

                ColumnLayout {
                    anchors.centerIn: parent
                    spacing: 8

                    Label {
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("VIDEO")
                        color: Theme.muted
                        font.pixelSize: 12
                        font.bold: true
                    }
                    Label {
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("图传未接入")
                        color: Theme.text
                        font.pixelSize: 24
                        font.bold: true
                    }
                    Label {
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("M0 之后接入 UDP 3334 / HEVC 1080p60")
                        color: Theme.muted
                        font.pixelSize: Theme.bodySize
                    }
                }
            }

            ColumnLayout {
                Layout.fillHeight: true
                Layout.preferredWidth: 440
                Layout.minimumWidth: 400
                spacing: Theme.spacing

                HealthPanel {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    health: app.health
                    record: app.record
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true

            Label {
                text: qsTr("遥测通道：%1 / %2 已收到").arg(app.activeChannels).arg(app.downlinkChannels)
                color: Theme.muted
                font.pixelSize: Theme.smallSize
            }
            Item { Layout.fillWidth: true }
            Label {
                text: qsTr("前端壳 · 完整面板与图传待后续批次")
                color: Theme.muted
                font.pixelSize: Theme.smallSize
            }
        }
    }

    HealthWindow {}
    SettingsWindow {}
}
