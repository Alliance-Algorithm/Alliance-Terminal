import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "."

Rectangle {
    id: root
    implicitHeight: Theme.barHeight
    color: Theme.surface

    readonly property color allyTone: Theme.allyColor(app.isRedPerspective)
    readonly property bool linkActive: app.linkState === "active"
    readonly property bool mqttOn: app.health.mqttConnected === true
    readonly property bool ipcOn: app.health.ipcConnected === true
    readonly property bool hasAlert: !linkActive || app.runtimeMessage.length > 0

    function statusSummaryText() {
        if (app.runtimeMessage.length > 0) {
            return app.runtimeMessage
        }
        if (!root.linkActive) {
            return app.supervisorLabel !== "未知"
                   ? ("节点离线 · " + app.supervisorLabel)
                   : "等待通信节点"
        }
        var parts = []
        if (root.mqttOn) {
            var p50 = app.health.latencyP50Us !== undefined
                      ? (Number(app.health.latencyP50Us) / 1000.0).toFixed(1) + " ms"
                      : "--"
            parts.push("MQTT " + p50)
        } else {
            parts.push("MQTT 离线")
        }
        parts.push("RMCS " + (root.ipcOn ? (app.activeChannels + "/" + app.downlinkChannels) : "降级"))
        if (videoController.framesDecoded > 0) {
            parts.push("HEVC " + videoController.fps.toFixed(0) + " fps")
        }
        if (app.inMatch) {
            parts.push("比赛中")
        }
        return parts.join("  ·  ")
    }

    // Single structural bottom hairline
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: Theme.divider
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.space3
        anchors.rightMargin: Theme.space3
        spacing: Theme.space3

        // Brand emblem + title
        RowLayout {
            spacing: Theme.space2

            LineIcon {
                name: "logo"
                width: 16
                height: 16
                strokeWidth: 1.6
                color: root.allyTone
            }

            Label {
                text: "Alliance-Terminal"
                color: Theme.text
                font.pixelSize: Theme.bodySize
                font.weight: Font.DemiBold
            }
        }

        // Hairline separator
        Rectangle {
            Layout.preferredWidth: 1
            Layout.preferredHeight: 14
            color: Theme.divider
        }

        // Borderless tonal ClientID chip
        Rectangle {
            implicitWidth: cidRow.implicitWidth + Theme.space3
            implicitHeight: Theme.badgeHeight
            radius: Theme.radiusSm
            color: Theme.panelAlt

            RowLayout {
                id: cidRow
                anchors.centerIn: parent
                spacing: Theme.space1 + 2

                Rectangle {
                    Layout.preferredWidth: 6
                    Layout.preferredHeight: 6
                    radius: 3
                    color: root.allyTone
                }

                Label {
                    text: Theme.clientIdShort(app.clientId)
                    color: Theme.textSecondary
                    font.pixelSize: Theme.smallSize
                    font.family: Theme.fontMono
                    font.weight: Font.Medium
                }
            }
        }

        // Inline borderless telemetry status readout
        RowLayout {
            Layout.maximumWidth: 420
            spacing: Theme.space1 + 2

            Rectangle {
                Layout.preferredWidth: 6
                Layout.preferredHeight: 6
                radius: 3
                color: root.linkActive
                       ? (root.mqttOn ? Theme.good : Theme.accent)
                       : Theme.warn
            }

            Label {
                Layout.fillWidth: true
                elide: Text.ElideRight
                color: root.hasAlert ? Theme.warn : Theme.muted
                font.pixelSize: Theme.smallSize
                font.family: root.linkActive && app.runtimeMessage.length === 0
                             ? Theme.fontMono
                             : Theme.fontSans
                text: root.statusSummaryText()
            }
        }

        // Low-disk warning chip (shown only under warning/stop conditions)
        Rectangle {
            visible: app.diskWarn || app.diskStopped
            implicitWidth: diskRow.implicitWidth + Theme.space3
            implicitHeight: Theme.badgeHeight
            radius: Theme.radiusSm
            color: app.diskStopped
                   ? Qt.rgba(Theme.bad.r, Theme.bad.g, Theme.bad.b, 0.18)
                   : Qt.rgba(Theme.warn.r, Theme.warn.g, Theme.warn.b, 0.16)

            RowLayout {
                id: diskRow
                anchors.centerIn: parent
                spacing: Theme.space1

                LineIcon {
                    name: "alert"
                    width: 12
                    height: 12
                    color: app.diskStopped ? Theme.bad : Theme.warn
                }

                Label {
                    text: (app.diskStopped ? "停录 · " : "低磁盘 · ") + app.diskFreeMib + " MiB"
                    color: app.diskStopped ? Theme.bad : Theme.warn
                    font.pixelSize: Theme.smallSize
                    font.family: Theme.fontMono
                    font.weight: Font.Medium
                }
            }
        }

        Item { Layout.fillWidth: true }

        // Action cluster (borderless ghost / tonal controls)
        RowLayout {
            spacing: Theme.space1

            // Record toggle
            Rectangle {
                implicitWidth: recRow.implicitWidth + Theme.space3 + 4
                implicitHeight: Theme.controlHeight
                radius: Theme.radiusSm
                opacity: root.linkActive ? 1.0 : 0.42
                color: app.recordActive
                       ? Qt.rgba(Theme.bad.r, Theme.bad.g, Theme.bad.b, 0.16)
                       : (recMouse.containsMouse ? Theme.panelHover : "transparent")

                RowLayout {
                    id: recRow
                    anchors.centerIn: parent
                    spacing: Theme.space1 + 2

                    LineIcon {
                        name: app.recordActive ? "stop-record" : "record"
                        width: 13
                        height: 13
                        color: app.recordActive
                               ? Theme.bad
                               : (recMouse.containsMouse ? Theme.text : Theme.muted)
                    }

                    Label {
                        text: app.recordActive ? "停止内录" : "内录"
                        color: app.recordActive
                               ? Theme.text
                               : (recMouse.containsMouse ? Theme.text : Theme.textSecondary)
                        font.pixelSize: Theme.smallSize
                        font.weight: app.recordActive ? Font.DemiBold : Font.Normal
                    }
                }

                MouseArea {
                    id: recMouse
                    anchors.fill: parent
                    enabled: root.linkActive
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: app.toggleRecord()
                }
            }

            // Fullscreen toggle
            Rectangle {
                implicitWidth: fsRow.implicitWidth + Theme.space3 + 4
                implicitHeight: Theme.controlHeight
                radius: Theme.radiusSm
                color: fsMouse.containsMouse ? Theme.panelHover : "transparent"

                RowLayout {
                    id: fsRow
                    anchors.centerIn: parent
                    spacing: Theme.space1 + 2

                    LineIcon {
                        name: layoutController.windowMode === "borderless_fullscreen"
                              ? "exit-fullscreen"
                              : "fullscreen"
                        width: 13
                        height: 13
                        color: fsMouse.containsMouse ? Theme.text : Theme.muted
                    }

                    Label {
                        text: layoutController.windowMode === "borderless_fullscreen" ? "退出全屏" : "全屏"
                        color: fsMouse.containsMouse ? Theme.text : Theme.textSecondary
                        font.pixelSize: Theme.smallSize
                    }
                }

                MouseArea {
                    id: fsMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: layoutController.toggleFullscreen()
                }
            }

            // Settings button
            Rectangle {
                implicitWidth: setRow.implicitWidth + Theme.space3 + 4
                implicitHeight: Theme.controlHeight
                radius: Theme.radiusSm
                color: setMouse.containsMouse ? Theme.panelHover : Theme.panelAlt

                RowLayout {
                    id: setRow
                    anchors.centerIn: parent
                    spacing: Theme.space1 + 2

                    LineIcon {
                        name: "settings"
                        width: 13
                        height: 13
                        color: setMouse.containsMouse ? Theme.text : Theme.textSecondary
                    }

                    Label {
                        text: "设置"
                        color: Theme.text
                        font.pixelSize: Theme.smallSize
                        font.weight: Font.Medium
                    }
                }

                MouseArea {
                    id: setMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: app.openSettings("layout")
                }
            }
        }
    }
}
