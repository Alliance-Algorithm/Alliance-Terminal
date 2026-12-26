import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ".."

Item {
    id: root
    property string cardId: "health-summary"
    property string cardTitle: "链路遥测"
    property string cardDescription: ""
    property bool isHud: false
    property bool editing: false

    readonly property bool linkActive: app.linkState === "active"
    readonly property bool mqttOn: app.health.mqttConnected === true
    readonly property bool ipcOn: app.health.ipcConnected === true
    readonly property bool tallLayout: root.height >= 128 || root.width < 220

    function formatMs(us) {
        if (us === undefined || us === null) {
            return "--"
        }
        return (Number(us) / 1000.0).toFixed(1)
    }

    function mqttCompactText() {
        if (!root.linkActive) return "--"
        if (!root.mqttOn) return "离线"
        return formatMs(app.health.latencyP50Us) + " ms"
    }

    function mqttFullText() {
        if (!root.linkActive) return "--"
        if (!root.mqttOn) return "离线"
        return "p50 " + formatMs(app.health.latencyP50Us)
               + " / p99 " + formatMs(app.health.latencyP99Us) + " ms"
    }

    function rmcsCompactText() {
        if (!root.linkActive) return "--"
        return root.ipcOn ? (app.activeChannels + "/" + app.downlinkChannels) : "降级"
    }

    function rmcsFullText() {
        if (!root.linkActive) return "--"
        var ch = app.activeChannels + "/" + app.downlinkChannels + " ch"
        return root.ipcOn ? ch : ("降级 · " + ch)
    }

    function videoCompactText() {
        if (videoController.framesDecoded > 0) {
            return videoController.fps.toFixed(0) + " fps"
        }
        return videoController.videoConnected ? "等待帧" : "无信号"
    }

    function videoFullText() {
        if (videoController.framesDecoded > 0) {
            return videoController.fps.toFixed(0) + " fps · "
                   + (videoController.bitrateKbps / 1000.0).toFixed(1) + " Mbps"
        }
        return videoController.videoConnected ? "等待关键帧" : "无信号"
    }

    function storageCompactText() {
        if (app.diskFreeMib > 0) {
            return (app.diskFreeMib / 1024.0).toFixed(1) + "G"
        }
        return app.recordActive ? "录制中" : "--"
    }

    function storageFullText() {
        var gb = app.diskFreeMib > 0 ? ((app.diskFreeMib / 1024.0).toFixed(1) + " GB") : "--"
        return (app.recordActive ? "录制中 · " : "待机 · ") + gb
    }

    readonly property var metricsModel: [
        {
            shortLabel: "MQTT",
            fullLabel: "MQTT 延迟",
            shortVal: root.mqttCompactText(),
            fullVal: root.mqttFullText(),
            dot: root.mqttOn ? Theme.good : (root.linkActive ? Theme.warn : Theme.subtle),
            valColor: root.mqttOn ? Theme.text : Theme.muted,
            ratio: -1
        },
        {
            shortLabel: "RMCS",
            fullLabel: "RMCS 通道",
            shortVal: root.rmcsCompactText(),
            fullVal: root.rmcsFullText(),
            dot: root.linkActive ? (root.ipcOn ? Theme.good : Theme.muted) : Theme.subtle,
            valColor: root.ipcOn ? Theme.text : Theme.muted,
            ratio: -1
        },
        {
            shortLabel: "图传",
            fullLabel: "HEVC 图传",
            shortVal: root.videoCompactText(),
            fullVal: root.videoFullText(),
            dot: videoController.framesDecoded > 0 ? Theme.accent : Theme.subtle,
            valColor: videoController.framesDecoded > 0 ? Theme.text : Theme.muted,
            ratio: Math.min(1.0, Math.max(0.0, videoController.fps / 60.0))
        },
        {
            shortLabel: app.recordActive ? "内录" : "存储",
            fullLabel: "内录 / 存储",
            shortVal: root.storageCompactText(),
            fullVal: root.storageFullText(),
            dot: app.diskStopped
                 ? Theme.bad
                 : (app.diskWarn ? Theme.warn : (app.recordActive ? Theme.bad : Theme.subtle)),
            valColor: app.diskStopped ? Theme.bad : (app.diskWarn ? Theme.warn : Theme.textSecondary),
            ratio: -1
        }
    ]

    // -------------------------------------------------------------------------
    // Compact 2x2 horizontal-pill grid (default 6x2 / 4x2 / HUD chip)
    // -------------------------------------------------------------------------
    GridLayout {
        visible: !root.tallLayout
        anchors.fill: parent
        anchors.margins: Theme.space2
        columns: 2
        columnSpacing: Theme.space2
        rowSpacing: Theme.space1 + 2

        Repeater {
            model: root.metricsModel
            delegate: Rectangle {
                required property var modelData
                required property int index
                Layout.row: Math.floor(index / 2)
                Layout.column: index % 2
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                radius: Theme.radiusSm
                color: root.isHud ? Qt.rgba(0.07, 0.09, 0.13, 0.48) : Theme.panelAlt

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.space2
                    anchors.rightMargin: Theme.space2
                    spacing: Theme.space1 + 2

                    Rectangle {
                        Layout.preferredWidth: 5
                        Layout.preferredHeight: 5
                        radius: 2.5
                        color: modelData.dot
                    }

                    Label {
                        text: modelData.shortLabel
                        color: Theme.muted
                        font.pixelSize: Theme.smallSize
                    }

                    Item { Layout.fillWidth: true }

                    Label {
                        text: modelData.shortVal
                        color: modelData.valColor
                        font.pixelSize: Theme.smallSize
                        font.family: Theme.fontMono
                        font.weight: Font.Medium
                        elide: Text.ElideRight
                    }
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // Spacious 1x4 telemetry list with header & video framerate gauge bar
    // -------------------------------------------------------------------------
    ColumnLayout {
        visible: root.tallLayout
        anchors.fill: parent
        anchors.margins: Theme.space3
        spacing: Theme.space2

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space1 + 2

            LineIcon {
                name: "signal"
                width: 13
                height: 13
                color: Theme.muted
            }

            Label {
                text: "链路遥测"
                color: Theme.textSecondary
                font.pixelSize: Theme.smallSize
                font.weight: Font.Medium
            }

            Item { Layout.fillWidth: true }

            Label {
                visible: app.supervisorLabel !== "未知"
                text: app.supervisorLabel
                color: Theme.subtle
                font.pixelSize: Theme.microSize
            }
        }

        Repeater {
            model: root.metricsModel
            delegate: Rectangle {
                required property var modelData
                Layout.fillWidth: true
                Layout.fillHeight: true
                radius: Theme.radiusSm
                color: root.isHud ? Qt.rgba(0.07, 0.09, 0.13, 0.48) : Theme.panelAlt

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.space2
                    anchors.rightMargin: Theme.space2
                    anchors.topMargin: Theme.space1
                    anchors.bottomMargin: Theme.space1
                    spacing: Theme.space1

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space2

                        Rectangle {
                            Layout.preferredWidth: 6
                            Layout.preferredHeight: 6
                            radius: 3
                            color: modelData.dot
                        }

                        Label {
                            text: modelData.fullLabel
                            color: Theme.muted
                            font.pixelSize: Theme.smallSize
                            elide: Text.ElideRight
                        }

                        Item { Layout.fillWidth: true }

                        Label {
                            text: modelData.fullVal
                            color: modelData.valColor
                            font.pixelSize: Theme.smallSize
                            font.family: Theme.fontMono
                            font.weight: Font.Medium
                            elide: Text.ElideRight
                        }
                    }

                    Rectangle {
                        visible: modelData.ratio >= 0 && root.height >= 164
                        Layout.fillWidth: true
                        Layout.preferredHeight: 2
                        radius: 1
                        color: Qt.rgba(1, 1, 1, 0.07)

                        Rectangle {
                            width: parent.width * Math.max(0, modelData.ratio)
                            height: parent.height
                            radius: 1
                            color: Theme.accent
                        }
                    }
                }
            }
        }
    }
}
