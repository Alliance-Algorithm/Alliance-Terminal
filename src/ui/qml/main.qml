import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import "."

ApplicationWindow {
    id: root
    width: 1280
    height: 720
    minimumWidth: 1024
    minimumHeight: 600
    visible: true
    title: qsTr("Alliance Terminal")
    color: Theme.background

    readonly property var dash: app.dashboard || ({})
    readonly property bool isRed: dash.isRedPerspective === true
    readonly property color allyTone: Theme.allyColor(isRed)
    readonly property color enemyTone: Theme.enemyColor(isRed)
    readonly property var rings: dash.rings || []
    readonly property var allyCards: dash.allyCards || []
    readonly property var enemyCards: dash.enemyCards || []

    readonly property bool linkActive: app.linkState === "active"
    readonly property bool ipcOn: app.health.ipcConnected === true
    readonly property bool mqttOn: app.health.mqttConnected === true
    readonly property bool hasLinkAlert: !root.linkActive || app.runtimeMessage.length > 0
    readonly property bool linkAlertFatal: app.linkState === "fatal"
                                           || app.runtimeMessage.indexOf(qsTr("无法启动")) === 0
    readonly property color linkAlertColor: linkAlertFatal ? Theme.bad : Theme.warn
    readonly property string linkAlertText: app.runtimeMessage.length > 0
                                            ? app.runtimeMessage
                                            : (app.linkError.length > 0
                                               ? qsTr("展示链路未就绪（%1）：%2").arg(app.linkState).arg(app.linkError)
                                               : qsTr("正在连接通信进程（%1）...").arg(app.linkState))

    function ringAt(index) {
        return index < rings.length ? rings[index] : ({})
    }

    function ringColor(ring) {
        return ring.colorSide === "enemy" ? root.enemyTone : root.allyTone
    }

    function formatLatencyMs(us) {
        if (us === undefined || us === null) {
            return "--"
        }
        return (Number(us) / 1000.0).toFixed(1) + " ms"
    }

    function formatAge(ms) {
        if (ms === undefined || ms === null) {
            return "--"
        }
        var v = Number(ms)
        if (v < 1000) {
            return v + " ms"
        }
        return (v / 1000.0).toFixed(1) + " s"
    }

    onClosing: function(close) {
        close.accepted = false
        app.hideMainWindow()
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 8

        // =====================================================================
        // Top Bar (~14.5% height; 156px on 1080p)
        // =====================================================================
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(128, Math.round(root.height * 0.145))
            color: Theme.panel
            radius: Theme.radius
            border.color: Theme.panelBorder

            RowLayout {
                anchors.fill: parent
                anchors.margins: 10
                spacing: 12

                // Left + Center: 4 health rings + economy/damage + CP ratio
                ColumnLayout {
                    id: topMatchCol
                    readonly property int ringRowHeight: Math.max(58, Math.min(72, Math.round(root.height * 0.068)))
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 8

                    // Row 1: 4 Health Rings (fixed compact rounded rectangles, widened spacing)
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.fillHeight: false
                        Layout.minimumHeight: topMatchCol.ringRowHeight
                        Layout.preferredHeight: topMatchCol.ringRowHeight
                        Layout.maximumHeight: topMatchCol.ringRowHeight
                        spacing: Math.max(24, Math.min(56, Math.round(root.width * 0.028)))

                        Item { Layout.fillWidth: true }

                        HealthRing {
                            readonly property var r: root.ringAt(0)
                            Layout.preferredWidth: Math.max(108, Math.min(156, Math.round(root.width * 0.09)))
                            Layout.fillHeight: true
                            label: qsTr("己方基地")
                            healthText: r.healthText || "--"
                            ratio: r.ratio || 0.0
                            hasData: r.hasData === true
                            ringColor: root.ringColor(r)
                            breathing: r.breathing === true
                            destroyed: r.destroyed === true
                        }

                        HealthRing {
                            readonly property var r: root.ringAt(1)
                            Layout.preferredWidth: Math.max(108, Math.min(156, Math.round(root.width * 0.09)))
                            Layout.fillHeight: true
                            label: qsTr("己方前哨")
                            healthText: r.healthText || "--"
                            ratio: r.ratio || 0.0
                            hasData: r.hasData === true
                            ringColor: root.ringColor(r)
                            breathing: r.breathing === true
                            destroyed: r.destroyed === true
                        }

                        Item { Layout.preferredWidth: Math.max(36, Math.min(72, Math.round(root.width * 0.036))) }

                        HealthRing {
                            readonly property var r: root.ringAt(2)
                            Layout.preferredWidth: Math.max(108, Math.min(156, Math.round(root.width * 0.09)))
                            Layout.fillHeight: true
                            label: qsTr("敌方前哨")
                            healthText: r.healthText || "--"
                            ratio: r.ratio || 0.0
                            hasData: r.hasData === true
                            ringColor: root.ringColor(r)
                            breathing: r.breathing === true
                            destroyed: r.destroyed === true
                        }

                        HealthRing {
                            readonly property var r: root.ringAt(3)
                            Layout.preferredWidth: Math.max(108, Math.min(156, Math.round(root.width * 0.09)))
                            Layout.fillHeight: true
                            label: qsTr("敌方基地")
                            healthText: r.healthText || "--"
                            ratio: r.ratio || 0.0
                            hasData: r.hasData === true
                            ringColor: root.ringColor(r)
                            breathing: r.breathing === true
                            destroyed: r.destroyed === true
                        }

                        Item { Layout.fillWidth: true }
                    }

                    // Row 2: Ally economy/damage | enlarged CP comparison (bottom-centered) | Enemy economy/damage
                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.minimumHeight: 40
                        Layout.preferredHeight: 46
                        implicitHeight: 46

                        // Ally economy & damage (left of center CP box)
                        RowLayout {
                            anchors.right: cpBox.left
                            anchors.rightMargin: 20
                            anchors.verticalCenter: cpBox.verticalCenter
                            spacing: 14

                            RowLayout {
                                spacing: 4
                                Label { text: qsTr("经济"); color: root.allyTone; font.pixelSize: Theme.smallSize; font.bold: true }
                                Label { text: dash.allyEconomyText || "--"; color: Theme.text; font.pixelSize: Theme.bodySize; font.bold: true }
                            }

                            RowLayout {
                                spacing: 4
                                Label { text: qsTr("伤害"); color: root.allyTone; font.pixelSize: Theme.smallSize; font.bold: true }
                                Label { text: dash.allyDamageText || "--"; color: Theme.text; font.pixelSize: Theme.bodySize; font.bold: true }
                            }
                        }

                        // Center CP comparison (exact bottom center of this area)
                        Rectangle {
                            id: cpBox
                            anchors.horizontalCenter: parent.horizontalCenter
                            anchors.bottom: parent.bottom
                            width: Math.max(164, cpRow.implicitWidth + 36)
                            height: Math.max(36, Math.min(50, parent.height))
                            radius: 7
                            color: Theme.panelAlt
                            border.color: Theme.panelBorder

                            RowLayout {
                                id: cpRow
                                anchors.centerIn: parent
                                spacing: 8

                                Label {
                                    text: dash.allyCpText || "--"
                                    color: root.allyTone
                                    font.pixelSize: Math.max(20, Math.min(28, Math.round(cpBox.height * 0.56)))
                                    font.bold: true
                                }
                                Canvas {
                                    id: allyFlagIcon
                                    readonly property int iconSize: Math.max(14, Math.min(18, Math.round(cpBox.height * 0.40)))
                                    property color iconColor: root.allyTone
                                    Layout.preferredWidth: iconSize
                                    Layout.preferredHeight: iconSize
                                    onIconColorChanged: requestPaint()
                                    onWidthChanged: requestPaint()
                                    onHeightChanged: requestPaint()
                                    onPaint: {
                                        var ctx = getContext("2d")
                                        ctx.reset()
                                        var w = width
                                        var h = height
                                        ctx.strokeStyle = iconColor
                                        ctx.fillStyle = iconColor
                                        ctx.lineWidth = 1.8
                                        ctx.lineCap = "round"
                                        ctx.lineJoin = "round"
                                        // Pole on right, banner waving left
                                        ctx.beginPath()
                                        ctx.moveTo(w * 0.78, h * 0.14)
                                        ctx.lineTo(w * 0.78, h * 0.88)
                                        ctx.stroke()
                                        ctx.beginPath()
                                        ctx.moveTo(w * 0.76, h * 0.16)
                                        ctx.lineTo(w * 0.18, h * 0.24)
                                        ctx.lineTo(w * 0.30, h * 0.40)
                                        ctx.lineTo(w * 0.18, h * 0.56)
                                        ctx.lineTo(w * 0.76, h * 0.56)
                                        ctx.closePath()
                                        ctx.fill()
                                    }
                                }
                                Label {
                                    text: ":"
                                    color: Theme.muted
                                    font.pixelSize: Math.max(16, Math.min(22, Math.round(cpBox.height * 0.44)))
                                    font.bold: true
                                }
                                Canvas {
                                    id: enemyFlagIcon
                                    readonly property int iconSize: Math.max(14, Math.min(18, Math.round(cpBox.height * 0.40)))
                                    property color iconColor: root.enemyTone
                                    Layout.preferredWidth: iconSize
                                    Layout.preferredHeight: iconSize
                                    onIconColorChanged: requestPaint()
                                    onWidthChanged: requestPaint()
                                    onHeightChanged: requestPaint()
                                    onPaint: {
                                        var ctx = getContext("2d")
                                        ctx.reset()
                                        var w = width
                                        var h = height
                                        ctx.strokeStyle = iconColor
                                        ctx.fillStyle = iconColor
                                        ctx.lineWidth = 1.8
                                        ctx.lineCap = "round"
                                        ctx.lineJoin = "round"
                                        // Pole on left, banner waving right
                                        ctx.beginPath()
                                        ctx.moveTo(w * 0.22, h * 0.14)
                                        ctx.lineTo(w * 0.22, h * 0.88)
                                        ctx.stroke()
                                        ctx.beginPath()
                                        ctx.moveTo(w * 0.24, h * 0.16)
                                        ctx.lineTo(w * 0.82, h * 0.24)
                                        ctx.lineTo(w * 0.70, h * 0.40)
                                        ctx.lineTo(w * 0.82, h * 0.56)
                                        ctx.lineTo(w * 0.24, h * 0.56)
                                        ctx.closePath()
                                        ctx.fill()
                                    }
                                }
                                Label {
                                    text: dash.enemyCpText || "--"
                                    color: root.enemyTone
                                    font.pixelSize: Math.max(20, Math.min(28, Math.round(cpBox.height * 0.56)))
                                    font.bold: true
                                }
                            }
                        }

                        // Enemy economy & damage (right of center CP box)
                        RowLayout {
                            anchors.left: cpBox.right
                            anchors.leftMargin: 20
                            anchors.verticalCenter: cpBox.verticalCenter
                            spacing: 14

                            RowLayout {
                                spacing: 4
                                Label { text: qsTr("经济"); color: root.enemyTone; font.pixelSize: Theme.smallSize; font.bold: true }
                                Label { text: dash.enemyEconomyText || "--"; color: Theme.text; font.pixelSize: Theme.bodySize; font.bold: true }
                            }

                            RowLayout {
                                spacing: 4
                                Label { text: qsTr("伤害"); color: root.enemyTone; font.pixelSize: Theme.smallSize; font.bold: true }
                                Label { text: dash.enemyDamageText || "--"; color: Theme.text; font.pixelSize: Theme.bodySize; font.bold: true }
                            }
                        }
                    }
                }

                // Vertical separator
                Rectangle {
                    Layout.fillHeight: true
                    width: 1
                    color: Theme.panelBorder
                }

                // Right: Connection status summary (neutral colors; click opens HealthWindow)
                Rectangle {
                    id: connPanel
                    Layout.preferredWidth: 280
                    Layout.fillHeight: true
                    radius: 6
                    color: connArea.containsMouse ? Theme.panelAlt : "transparent"
                    border.color: connArea.containsMouse
                                  ? Theme.panelBorder
                                  : (root.hasLinkAlert
                                     ? Qt.rgba(root.linkAlertColor.r, root.linkAlertColor.g, root.linkAlertColor.b, 0.55)
                                     : "transparent")

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: root.hasLinkAlert ? 4 : 6
                        spacing: 3

                        // Compact link / startup failure notice inside the status box
                        Rectangle {
                            Layout.fillWidth: true
                            visible: root.hasLinkAlert
                            implicitHeight: alertRow.implicitHeight + 4
                            radius: 4
                            color: Qt.rgba(root.linkAlertColor.r, root.linkAlertColor.g, root.linkAlertColor.b, 0.16)
                            border.color: Qt.rgba(root.linkAlertColor.r, root.linkAlertColor.g, root.linkAlertColor.b, 0.5)

                            RowLayout {
                                id: alertRow
                                anchors.fill: parent
                                anchors.leftMargin: 6
                                anchors.rightMargin: 6
                                spacing: 5

                                Rectangle {
                                    Layout.preferredWidth: 6
                                    Layout.preferredHeight: 6
                                    radius: 3
                                    color: root.linkAlertColor
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: root.linkAlertText
                                    color: Theme.text
                                    font.pixelSize: 10
                                    elide: Text.ElideRight
                                }
                            }
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            columns: 2
                            columnSpacing: 10
                            rowSpacing: root.hasLinkAlert ? 1 : 4

                            Label { text: qsTr("MQTT"); color: Theme.muted; font.pixelSize: Theme.smallSize }
                            Label {
                                Layout.fillWidth: true
                                text: root.mqttOn
                                      ? qsTr("已连接 · %1").arg(root.formatLatencyMs(app.health.latencyP50Us))
                                      : (root.linkActive ? qsTr("未连接") : "--")
                                color: root.mqttOn ? Theme.good : Theme.muted
                                font.pixelSize: Theme.smallSize
                                font.bold: root.mqttOn
                                elide: Text.ElideRight
                            }

                            Label { text: qsTr("图传"); color: Theme.muted; font.pixelSize: Theme.smallSize }
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("未接入")
                                color: Theme.subtle
                                font.pixelSize: Theme.smallSize
                            }

                            Label { text: qsTr("本地 IPC"); color: Theme.muted; font.pixelSize: Theme.smallSize }
                            Label {
                                Layout.fillWidth: true
                                text: root.linkActive
                                      ? (root.ipcOn ? qsTr("已连接") : qsTr("未连接"))
                                      : "--"
                                color: root.linkActive ? (root.ipcOn ? Theme.good : Theme.bad) : Theme.muted
                                font.pixelSize: Theme.smallSize
                                font.bold: root.ipcOn
                            }

                            Label { text: qsTr("身份 / IP"); color: Theme.muted; font.pixelSize: Theme.smallSize }
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("ID %1 · %2")
                                          .arg(dash.clientIdText || "--")
                                          .arg(app.localIp)
                                color: Theme.text
                                font.pixelSize: Theme.smallSize
                                elide: Text.ElideRight
                            }

                            Label { text: qsTr("数据年龄"); color: Theme.muted; font.pixelSize: Theme.smallSize }
                            Label {
                                Layout.fillWidth: true
                                text: root.linkActive ? root.formatAge(app.health.lastDataAgeMs) : "--"
                                color: Theme.muted
                                font.pixelSize: Theme.smallSize
                            }
                        }
                    }

                    MouseArea {
                        id: connArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: app.showHealthWindow()
                    }

                    ToolTip.visible: connArea.containsMouse && root.hasLinkAlert
                    ToolTip.delay: 250
                    ToolTip.text: root.linkAlertText
                }

                // Far right: Settings (top) & Messages (bottom) buttons (neutral colors)
                ColumnLayout {
                    Layout.preferredWidth: 44
                    Layout.fillHeight: true
                    spacing: 8

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        radius: 6
                        color: settingsArea.containsMouse ? "#223042" : Theme.panelAlt
                        border.color: Theme.panelBorder

                        // Three horizontal bars icon
                        Column {
                            anchors.centerIn: parent
                            spacing: 4
                            Repeater {
                                model: 3
                                Rectangle { width: 18; height: 2; radius: 1; color: Theme.text }
                            }
                        }

                        MouseArea {
                            id: settingsArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: app.showSettingsWindow()
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        radius: 6
                        color: messagesArea.containsMouse ? "#223042" : Theme.panelAlt
                        border.color: Theme.panelBorder

                        // 2x2 grid icon
                        Grid {
                            anchors.centerIn: parent
                            columns: 2
                            spacing: 3
                            Repeater {
                                model: 4
                                Rectangle { width: 7; height: 7; radius: 1.5; color: Theme.text }
                            }
                        }

                        MouseArea {
                            id: messagesArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: app.showMessagesWindow()
                        }
                    }
                }
            }
        }

        // =====================================================================
        // Middle Row (~50% height): Left 16:9 Video Reserved | Right Map Reserved
        // =====================================================================
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: Math.round(root.height * 0.50)
            spacing: 8

            // Left: Video slot (strict 16:9 centered inside half-width container)
            Rectangle {
                id: videoSlotContainer
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                color: Theme.reservedBg
                radius: Theme.radius
                border.color: Theme.reservedBorder

                Rectangle {
                    readonly property real maxW: Math.max(0, videoSlotContainer.width - 8)
                    readonly property real maxH: Math.max(0, videoSlotContainer.height - 8)
                    readonly property real fitW: Math.min(maxW, maxH * 16.0 / 9.0)
                    width: fitW
                    height: fitW * 9.0 / 16.0
                    anchors.centerIn: parent
                    color: "#06090e"
                    border.color: Theme.panelBorder
                    radius: 4

                    Label {
                        anchors.centerIn: parent
                        text: qsTr("图传预留（16:9 · 未接入）")
                        color: Theme.subtle
                        font.pixelSize: Theme.bodySize
                    }
                }
            }

            // Right: Map slot (reserved)
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                color: Theme.reservedBg
                radius: Theme.radius
                border.color: Theme.reservedBorder

                Label {
                    anchors.centerIn: parent
                    text: qsTr("地图预留")
                    color: Theme.subtle
                    font.pixelSize: Theme.bodySize
                }
            }
        }

        // =====================================================================
        // Bottom Row (~35.5% height): Left 25% Ally Cards | Center 50% Reserved | Right 25% Enemy Cards
        // =====================================================================
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(216, Math.round(root.height * 0.34))
            spacing: 8

            // Left: 4 Ally Robot Cards (1, 3, 4, 7)
            ColumnLayout {
                Layout.fillHeight: true
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                spacing: 6

                Repeater {
                    model: 4
                    RobotCard {
                        required property int index
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        card: index < root.allyCards.length ? root.allyCards[index] : ({})
                        factionColor: root.allyTone
                    }
                }
            }

            // Center: 3rd Reserved Area (50% width)
            Rectangle {
                Layout.fillHeight: true
                Layout.fillWidth: true
                Layout.preferredWidth: 2
                color: Theme.reservedBg
                radius: Theme.radius
                border.color: Theme.reservedBorder

                Label {
                    anchors.centerIn: parent
                    text: qsTr("中央预留区")
                    color: Theme.subtle
                    font.pixelSize: Theme.bodySize
                }
            }

            // Right: 4 Enemy Robot Cards (1, 3, 4, 7)
            ColumnLayout {
                Layout.fillHeight: true
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                spacing: 6

                Repeater {
                    model: 4
                    RobotCard {
                        required property int index
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        card: index < root.enemyCards.length ? root.enemyCards[index] : ({})
                        factionColor: root.enemyTone
                    }
                }
            }
        }
    }

    HealthWindow {}
    SettingsWindow {}
    MessagesWindow {}
}
