import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import ".."

// Structured domain telemetry cards sharing stable IDs and sizes across Grid and HUD canvases.
Item {
    id: root
    property string cardId: ""
    property string cardTitle: ""
    property string cardDescription: ""
    property bool isHud: false
    property bool editing: false

    readonly property color allyTone: Theme.allyColor(app.isRedPerspective)
    readonly property color enemyTone: Theme.enemyColor(app.isRedPerspective)

    function formatCountdown(sec) {
        if (sec < 0) {
            return "--:--"
        }
        var m = Math.floor(sec / 60)
        var s = sec % 60
        return (m < 10 ? "0" : "") + m + ":" + (s < 10 ? "0" : "") + s
    }

    // =========================================================================
    // 1. match-top: Building HP gauges + Stage countdown & Ally/Enemy comparison
    // =========================================================================
    RowLayout {
        visible: root.cardId === "match-top"
        anchors.fill: parent
        anchors.margins: Theme.space2
        spacing: Theme.space2

        // Left: Ally Base & Outpost gauges
        Repeater {
            model: [
                { label: "己方基地", maxHp: "5000" },
                { label: "己方前哨", maxHp: "1500" }
            ]
            delegate: Rectangle {
                required property var modelData
                Layout.fillHeight: true
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                radius: Theme.radiusSm
                color: root.isHud ? Qt.rgba(0.07, 0.09, 0.13, 0.50) : Theme.panelAlt

                // Quiet top faction accent bar (2px)
                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: 2
                    radius: 1
                    color: root.allyTone
                    opacity: 0.85
                }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.space2
                    anchors.rightMargin: Theme.space2
                    anchors.topMargin: Theme.space2
                    anchors.bottomMargin: Theme.space2
                    spacing: Theme.space1

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space1

                        Label {
                            text: modelData.label
                            color: Theme.muted
                            font.pixelSize: Theme.microSize
                            elide: Text.ElideRight
                        }
                        Item { Layout.fillWidth: true }
                        Row {
                            spacing: 4
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "--"
                                color: Theme.text
                                font.pixelSize: Theme.bodySize
                                font.family: Theme.fontMono
                                font.weight: Font.DemiBold
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                visible: root.width >= 660
                                text: "/ " + modelData.maxHp
                                color: Theme.subtle
                                font.pixelSize: Theme.microSize
                                font.family: Theme.fontMono
                            }
                        }
                    }

                    // Segmented 4-quarter HP track
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 4

                        Rectangle {
                            anchors.fill: parent
                            radius: 2
                            color: Qt.rgba(1, 1, 1, 0.08)
                        }

                        Repeater {
                            model: 3
                            delegate: Rectangle {
                                required property int index
                                x: Math.round(parent.width * (index + 1) / 4.0)
                                width: 1
                                height: parent.height
                                color: Theme.background
                                opacity: 0.7
                            }
                        }
                    }
                }
            }
        }

        // Center: Countdown, live game stage & Ally-vs-Enemy numeric comparison
        Rectangle {
            Layout.fillHeight: true
            Layout.preferredWidth: Math.max(136, root.width * 0.25)
            radius: Theme.radiusSm
            color: root.isHud ? Qt.rgba(0.06, 0.08, 0.11, 0.62) : Theme.surface

            ColumnLayout {
                anchors.fill: parent
                anchors.leftMargin: Theme.space2
                anchors.rightMargin: Theme.space2
                anchors.topMargin: Theme.space1
                anchors.bottomMargin: Theme.space1
                spacing: 2

                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    spacing: Theme.space2

                    Rectangle {
                        Layout.preferredWidth: 6
                        Layout.preferredHeight: 6
                        radius: 3
                        color: app.inMatch ? Theme.warn : Theme.subtle
                    }

                    Label {
                        text: root.formatCountdown(app.stageCountdownSec)
                        color: app.inMatch ? Theme.warn : Theme.text
                        font.pixelSize: 16
                        font.family: Theme.fontMono
                        font.bold: true
                    }

                    Label {
                        text: Theme.gameStageLabel(app.gameStage)
                        color: Theme.muted
                        font.pixelSize: Theme.microSize
                    }
                }

                // Compact Ally vs Enemy numeric comparison strip
                RowLayout {
                    visible: root.width >= 600
                    Layout.alignment: Qt.AlignHCenter
                    spacing: Theme.space2

                    Label {
                        text: "金币 -- : --"
                        color: Theme.subtle
                        font.pixelSize: Theme.microSize
                        font.family: Theme.fontMono
                    }

                    Rectangle {
                        Layout.preferredWidth: 1
                        Layout.preferredHeight: 8
                        color: Theme.divider
                    }

                    Label {
                        text: "占领 -- : --"
                        color: Theme.subtle
                        font.pixelSize: Theme.microSize
                        font.family: Theme.fontMono
                    }
                }
            }
        }

        // Right: Enemy Outpost & Base gauges (mirrored alignment)
        Repeater {
            model: [
                { label: "敌方前哨", maxHp: "1500" },
                { label: "敌方基地", maxHp: "5000" }
            ]
            delegate: Rectangle {
                required property var modelData
                Layout.fillHeight: true
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                radius: Theme.radiusSm
                color: root.isHud ? Qt.rgba(0.07, 0.09, 0.13, 0.50) : Theme.panelAlt

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: 2
                    radius: 1
                    color: root.enemyTone
                    opacity: 0.85
                }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.space2
                    anchors.rightMargin: Theme.space2
                    anchors.topMargin: Theme.space2
                    anchors.bottomMargin: Theme.space2
                    spacing: Theme.space1

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space1

                        Label {
                            text: modelData.label
                            color: Theme.muted
                            font.pixelSize: Theme.microSize
                            elide: Text.ElideRight
                        }
                        Item { Layout.fillWidth: true }
                        Row {
                            spacing: 4
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "--"
                                color: Theme.text
                                font.pixelSize: Theme.bodySize
                                font.family: Theme.fontMono
                                font.weight: Font.DemiBold
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                visible: root.width >= 660
                                text: "/ " + modelData.maxHp
                                color: Theme.subtle
                                font.pixelSize: Theme.microSize
                                font.family: Theme.fontMono
                            }
                        }
                    }

                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 4

                        Rectangle {
                            anchors.fill: parent
                            radius: 2
                            color: Qt.rgba(1, 1, 1, 0.08)
                        }

                        Repeater {
                            model: 3
                            delegate: Rectangle {
                                required property int index
                                x: Math.round(parent.width * (index + 1) / 4.0)
                                width: 1
                                height: parent.height
                                color: Theme.background
                                opacity: 0.7
                            }
                        }
                    }
                }
            }
        }
    }

    // =========================================================================
    // 2. ally-robots / enemy-robots: Clean borderless unit rows with 2px stripe
    // =========================================================================
    ColumnLayout {
        id: rosterCol
        visible: root.cardId === "ally-robots" || root.cardId === "enemy-robots"
        anchors.fill: parent
        anchors.margins: root.width < 200 ? Theme.space2 : Theme.space3
        spacing: Theme.space2

        readonly property bool isAlly: root.cardId === "ally-robots"
        readonly property color sideTone: isAlly ? root.allyTone : root.enemyTone
        readonly property string sideName: (isAlly ? app.isRedPerspective : !app.isRedPerspective)
                                           ? "红方"
                                           : "蓝方"

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space1 + 2

            Rectangle {
                Layout.preferredWidth: 6
                Layout.preferredHeight: 6
                radius: 3
                color: rosterCol.sideTone
            }

            Label {
                text: rosterCol.isAlly ? "己方编队" : "敌方编队"
                color: Theme.textSecondary
                font.pixelSize: Theme.smallSize
                font.weight: Font.Medium
            }

            Item { Layout.fillWidth: true }

            Label {
                text: rosterCol.sideName + " · 4 单位"
                color: Theme.subtle
                font.pixelSize: Theme.microSize
            }
        }

        Repeater {
            model: [
                { code: "01", role: "英雄" },
                { code: "03", role: "步兵" },
                { code: "04", role: "步兵" },
                { code: "07", role: "哨兵" }
            ]
            delegate: Rectangle {
                required property var modelData
                readonly property color tone: rosterCol.sideTone
                Layout.fillWidth: true
                Layout.fillHeight: true
                radius: Theme.radiusSm
                color: root.isHud ? Qt.rgba(0.07, 0.09, 0.13, 0.45) : Theme.panelAlt
                clip: true

                // Crisp 2px left faction stripe (replaces loud boxed borders)
                Rectangle {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: 2
                    color: tone
                    opacity: 0.85
                }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.space2 + 2
                    anchors.rightMargin: Theme.space2
                    anchors.topMargin: Theme.space1
                    anchors.bottomMargin: Theme.space1
                    spacing: Theme.space1

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space1 + 2

                        Label {
                            text: modelData.code
                            color: Theme.text
                            font.pixelSize: Theme.smallSize
                            font.family: Theme.fontMono
                            font.bold: true
                        }

                        Label {
                            visible: root.width >= 155
                            text: modelData.role
                            color: Theme.muted
                            font.pixelSize: Theme.smallSize
                        }

                        Item { Layout.fillWidth: true }

                        Label {
                            text: "-- / --"
                            color: Theme.textSecondary
                            font.pixelSize: Theme.smallSize
                            font.family: Theme.fontMono
                        }

                        Label {
                            visible: rosterCol.isAlly && root.width >= 225
                            text: "弹 --"
                            color: Theme.subtle
                            font.pixelSize: Theme.microSize
                            font.family: Theme.fontMono
                        }
                    }

                    // Segmented 3px HP track
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 3

                        Rectangle {
                            anchors.fill: parent
                            radius: 1.5
                            color: Qt.rgba(1, 1, 1, 0.08)
                        }

                        Repeater {
                            model: 3
                            delegate: Rectangle {
                                required property int index
                                x: Math.round(parent.width * (index + 1) / 4.0)
                                width: 1
                                height: parent.height
                                color: Theme.background
                                opacity: 0.65
                            }
                        }
                    }
                }
            }
        }
    }

    // =========================================================================
    // 3. tactical-map: 28x15m architectural field wireframe with perspective markers
    // =========================================================================
    ColumnLayout {
        visible: root.cardId === "tactical-map"
        anchors.fill: parent
        anchors.margins: Theme.space3
        spacing: Theme.space2

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space1 + 2

            LineIcon {
                name: "map"
                width: 13
                height: 13
                color: Theme.muted
            }

            Label {
                text: "战场态势图"
                color: Theme.textSecondary
                font.pixelSize: Theme.smallSize
                font.weight: Font.Medium
            }

            Item { Layout.fillWidth: true }

            Label {
                text: "28×15 m  ·  " + (app.isRedPerspective ? "红方视角" : "蓝方视角")
                color: Theme.subtle
                font.pixelSize: Theme.microSize
                font.family: Theme.fontMono
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: Theme.radiusSm
            color: root.isHud ? Qt.rgba(0.05, 0.06, 0.09, 0.45) : Theme.surface

            Canvas {
                id: arenaCanvas
                anchors.fill: parent
                anchors.margins: Theme.space2
                antialiasing: true
                property bool redPerspective: app.isRedPerspective
                onRedPerspectiveChanged: requestPaint()
                onWidthChanged: requestPaint()
                onHeightChanged: requestPaint()

                onPaint: {
                    var ctx = getContext("2d")
                    ctx.reset()
                    if (width < 40 || height < 24) {
                        return
                    }

                    // Fit exact 28:15 RoboMaster arena ratio inside available bounds
                    var padBottom = 14
                    var availW = width - 4
                    var availH = Math.max(20, height - padBottom - 4)
                    var aspect = 28.0 / 15.0
                    var fw = Math.min(availW, availH * aspect)
                    var fh = fw / aspect
                    var fx = Math.round((width - fw) * 0.5) + 0.5
                    var fy = Math.round((availH - fh) * 0.5) + 2.5

                    // Subtle 4m coordinate grid (7 x 4 divisions)
                    ctx.strokeStyle = "#191f2b"
                    ctx.lineWidth = 1
                    for (var c = 1; c < 7; ++c) {
                        var gx = fx + fw * c / 7.0
                        ctx.beginPath()
                        ctx.moveTo(gx, fy)
                        ctx.lineTo(gx, fy + fh)
                        ctx.stroke()
                    }
                    for (var r = 1; r < 4; ++r) {
                        var gy = fy + fh * r / 4.0
                        ctx.beginPath()
                        ctx.moveTo(fx, gy)
                        ctx.lineTo(fx + fw, gy)
                        ctx.stroke()
                    }

                    // Dashed center midline (x = 14m)
                    ctx.save()
                    ctx.strokeStyle = "#283142"
                    if (ctx.setLineDash) {
                        ctx.setLineDash([4, 4])
                    }
                    ctx.beginPath()
                    ctx.moveTo(fx + fw * 0.5, fy)
                    ctx.lineTo(fx + fw * 0.5, fy + fh)
                    ctx.stroke()
                    ctx.restore()

                    // Central control zone ring
                    ctx.strokeStyle = "#2b3547"
                    ctx.lineWidth = 1.2
                    ctx.beginPath()
                    ctx.arc(fx + fw * 0.5, fy + fh * 0.5, Math.min(fw, fh) * 0.14, 0, Math.PI * 2)
                    ctx.stroke()

                    // Arena perimeter outline
                    ctx.strokeStyle = "#2d3748"
                    ctx.lineWidth = 1
                    ctx.strokeRect(fx, fy, fw, fh)

                    // Ally (left) & Enemy (right) base + outpost geometric markers
                    var leftColor = root.allyTone.toString()
                    var rightColor = root.enemyTone.toString()

                    function drawDiamond(cx, cy, rad, colorStr) {
                        ctx.save()
                        ctx.strokeStyle = colorStr
                        ctx.fillStyle = colorStr
                        ctx.globalAlpha = 0.22
                        ctx.beginPath()
                        ctx.moveTo(cx, cy - rad)
                        ctx.lineTo(cx + rad, cy)
                        ctx.lineTo(cx, cy + rad)
                        ctx.lineTo(cx - rad, cy)
                        ctx.closePath()
                        ctx.fill()
                        ctx.globalAlpha = 0.85
                        ctx.lineWidth = 1.3
                        ctx.stroke()
                        ctx.restore()
                    }

                    var baseR = Math.max(4, Math.min(8, fh * 0.065))
                    var outR = Math.max(3, baseR * 0.72)

                    // Left side: Ally base & outpost
                    drawDiamond(fx + fw * 0.08, fy + fh * 0.50, baseR, leftColor)
                    drawDiamond(fx + fw * 0.30, fy + fh * 0.28, outR, leftColor)

                    // Right side: Enemy base & outpost
                    drawDiamond(fx + fw * 0.92, fy + fh * 0.50, baseR, rightColor)
                    drawDiamond(fx + fw * 0.70, fy + fh * 0.72, outR, rightColor)

                    // Subtle bottom scale ticks (0m / 14m / 28m)
                    ctx.fillStyle = "#525c6e"
                    ctx.font = "10px \"" + Theme.fontMono + "\""
                    var labelY = fy + fh + 11
                    ctx.textAlign = "left"
                    ctx.fillText("0m", fx, labelY)
                    ctx.textAlign = "center"
                    ctx.fillText("14m", fx + fw * 0.5, labelY)
                    ctx.textAlign = "right"
                    ctx.fillText("28m", fx + fw, labelY)
                }
            }

            Label {
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: Theme.space2
                text: "等待裁判系统定位流"
                color: Theme.subtle
                font.pixelSize: Theme.microSize
            }
        }
    }

    // =========================================================================
    // 4. tactical-ops: Structured performance selector & remote ammo buy panel
    // =========================================================================
    ColumnLayout {
        visible: root.cardId === "tactical-ops"
        anchors.fill: parent
        anchors.margins: Theme.space3
        spacing: Theme.space2

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space1 + 2

            LineIcon {
                name: "sliders"
                width: 13
                height: 13
                color: Theme.muted
            }

            Label {
                text: "战术指令"
                color: Theme.textSecondary
                font.pixelSize: Theme.smallSize
                font.weight: Font.Medium
            }

            Item { Layout.fillWidth: true }

            Label {
                text: app.inMatch ? "比赛就绪" : "非比赛阶段"
                color: app.inMatch ? Theme.good : Theme.subtle
                font.pixelSize: Theme.microSize
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.space2

            // Left: Performance system presets (shooter + chassis)
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                radius: Theme.radiusSm
                color: root.isHud ? Qt.rgba(0.07, 0.09, 0.13, 0.45) : Theme.panelAlt

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: Theme.space3
                    spacing: Theme.space2

                    Label {
                        text: "性能体系"
                        color: Theme.muted
                        font.pixelSize: Theme.smallSize
                        font.weight: Font.Medium
                    }

                    // Shooter priority segmented preview
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space1

                        Label {
                            text: "发射机构"
                            color: Theme.subtle
                            font.pixelSize: Theme.microSize
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space1

                            Repeater {
                                model: ["冷却优先", "爆发优先"]
                                delegate: Rectangle {
                                    required property string modelData
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 26
                                    radius: Theme.radiusSm
                                    color: Theme.surface
                                    opacity: 0.78

                                    Label {
                                        anchors.centerIn: parent
                                        text: modelData
                                        color: Theme.muted
                                        font.pixelSize: Theme.smallSize
                                    }
                                }
                            }
                        }
                    }

                    // Chassis priority segmented preview
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space1

                        Label {
                            text: "底盘性能"
                            color: Theme.subtle
                            font.pixelSize: Theme.microSize
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space1

                            Repeater {
                                model: ["血量优先", "功率优先"]
                                delegate: Rectangle {
                                    required property string modelData
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 26
                                    radius: Theme.radiusSm
                                    color: Theme.surface
                                    opacity: 0.78

                                    Label {
                                        anchors.centerIn: parent
                                        text: modelData
                                        color: Theme.muted
                                        font.pixelSize: Theme.smallSize
                                    }
                                }
                            }
                        }
                    }

                    Item { Layout.fillHeight: true }
                }
            }

            // Right: Remote ammo purchase panel
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                radius: Theme.radiusSm
                color: root.isHud ? Qt.rgba(0.07, 0.09, 0.13, 0.45) : Theme.panelAlt

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: Theme.space3
                    spacing: Theme.space2

                    RowLayout {
                        Layout.fillWidth: true
                        Label {
                            text: "远程补弹"
                            color: Theme.muted
                            font.pixelSize: Theme.smallSize
                            font.weight: Font.Medium
                        }
                        Item { Layout.fillWidth: true }
                        Label {
                            text: "金币 -- G"
                            color: Theme.textSecondary
                            font.pixelSize: Theme.microSize
                            font.family: Theme.fontMono
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        spacing: Theme.space2

                        Repeater {
                            model: [
                                { amount: "+50 发", cost: "50 G" },
                                { amount: "+100 发", cost: "100 G" }
                            ]
                            delegate: Rectangle {
                                required property var modelData
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                Layout.maximumHeight: 68
                                radius: Theme.radiusSm
                                color: Theme.surface
                                opacity: 0.78

                                ColumnLayout {
                                    anchors.centerIn: parent
                                    spacing: 2

                                    Label {
                                        Layout.alignment: Qt.AlignHCenter
                                        text: modelData.amount
                                        color: Theme.textSecondary
                                        font.pixelSize: Theme.bodySize
                                        font.family: Theme.fontMono
                                        font.weight: Font.Medium
                                    }

                                    Label {
                                        Layout.alignment: Qt.AlignHCenter
                                        text: modelData.cost
                                        color: Theme.subtle
                                        font.pixelSize: Theme.microSize
                                        font.family: Theme.fontMono
                                    }
                                }
                            }
                        }
                    }

                    Label {
                        text: "上行限速 1 Hz · 待连接"
                        color: Theme.subtle
                        font.pixelSize: Theme.microSize
                        font.family: Theme.fontMono
                    }
                }
            }
        }
    }

    // =========================================================================
    // 5. Generic fallback for custom cards
    // =========================================================================
    ColumnLayout {
        visible: root.cardId !== "match-top"
                 && root.cardId !== "ally-robots"
                 && root.cardId !== "enemy-robots"
                 && root.cardId !== "tactical-map"
                 && root.cardId !== "tactical-ops"
        anchors.centerIn: parent
        spacing: Theme.space1

        Label {
            Layout.alignment: Qt.AlignHCenter
            text: root.cardTitle
            color: Theme.text
            font.pixelSize: Theme.bodySize
            font.weight: Font.Medium
        }
        Label {
            Layout.alignment: Qt.AlignHCenter
            text: root.cardDescription
            color: Theme.muted
            font.pixelSize: Theme.smallSize
        }
    }
}
