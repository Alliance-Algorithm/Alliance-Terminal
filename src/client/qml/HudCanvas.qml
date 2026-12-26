import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtMultimedia
import "."

ColumnLayout {
    id: root
    objectName: "hudCanvas"
    spacing: 0

    signal openAddCardRequested()

    readonly property bool linkActive: app.linkState === "active"

    // Edit bar sits cleanly above the 16:9 stage while editing so it never covers top HUD cards
    EditBar {
        Layout.fillWidth: true
        visible: layoutController.editing
        onOpenAddCardRequested: root.openAddCardRequested()
    }

    Item {
        id: hudStage
        Layout.fillWidth: true
        Layout.fillHeight: true

        readonly property var vp: layoutController.computeViewport16x9(width, height)

        // Matte black letterbox backdrop for non-16:9 windows
        Rectangle {
            anchors.fill: parent
            color: "#000000"
        }

        // Strict 16:9 video viewport; all HUD cards are anchored inside [0..1] of this rect
        Item {
            id: videoViewport
            objectName: "hudVideoViewport"
            x: hudStage.vp.x !== undefined ? hudStage.vp.x : 0
            y: hudStage.vp.y !== undefined ? hudStage.vp.y : 0
            width: hudStage.vp.w !== undefined ? hudStage.vp.w : hudStage.width
            height: hudStage.vp.h !== undefined ? hudStage.vp.h : hudStage.height
            clip: true

            Rectangle {
                anchors.fill: parent
                color: "#06080c"
            }

            VideoOutput {
                id: hudVideoOut
                anchors.fill: parent
                fillMode: VideoOutput.PreserveAspectFit
                rotation: videoController.rotationDeg

                Component.onCompleted: {
                    videoController.videoSink = hudVideoOut.videoSink
                }
                Component.onDestruction: {
                    if (videoController.videoSink === hudVideoOut.videoSink) {
                        videoController.videoSink = null
                    }
                }
            }

            // Minimalist standby placeholder when no video frame has arrived
            ColumnLayout {
                anchors.centerIn: parent
                visible: videoController.framesDecoded === 0
                spacing: Theme.space2

                LineIcon {
                    Layout.alignment: Qt.AlignHCenter
                    name: "video"
                    size: 30
                    strokeWidth: 1.15
                    color: Theme.subtle
                }

                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: videoController.videoConnected ? "等待 HEVC 关键帧" : "无图传信号"
                    color: Theme.muted
                    font.pixelSize: Theme.bodySize
                    font.weight: Font.Medium
                }

                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: {
                        var be = videoController.decoderBackend
                        var codecTag = (be && be !== "INIT" && be !== "init") ? be : "HEVC"
                        return "UDP :" + (app.nodeConfig.videoUdpPort || 3334)
                               + "  ·  " + codecTag + "  ·  16:9"
                    }
                    color: Theme.subtle
                    font.pixelSize: Theme.smallSize
                    font.family: Theme.fontMono
                }
            }

            // Borderless live video telemetry readout (bottom-left)
            Rectangle {
                visible: !layoutController.editing && videoController.framesDecoded > 0
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                anchors.margins: Theme.space3
                z: 25
                implicitWidth: vStatLabel.implicitWidth + Theme.space3 + 4
                implicitHeight: Theme.badgeHeight
                radius: Theme.radiusSm
                color: Qt.rgba(0.04, 0.05, 0.07, 0.72)

                Label {
                    id: vStatLabel
                    anchors.centerIn: parent
                    text: videoController.decoderBackend + "  "
                          + videoController.videoWidth + "×" + videoController.videoHeight + "  "
                          + videoController.fps.toFixed(1) + " fps  "
                          + (videoController.bitrateKbps / 1000.0).toFixed(1) + " Mbps  p50 "
                          + videoController.latencyP50Ms.toFixed(1) + " ms"
                    color: Theme.textSecondary
                    font.pixelSize: Theme.microSize
                    font.family: Theme.fontMono
                }
            }

            // Subtle 16:9 safe-margin hairline shown while editing
            Rectangle {
                visible: layoutController.editing
                anchors.fill: parent
                anchors.leftMargin: parent.width * 0.015
                anchors.rightMargin: parent.width * 0.015
                anchors.topMargin: parent.height * 0.015
                anchors.bottomMargin: parent.height * 0.015
                z: 5
                color: "transparent"
                border.color: Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.22)
                border.width: 1
            }

            // HUD overlay cards backed by stable HudLayoutModel
            Repeater {
                model: layoutController.hudModel

                delegate: Item {
                    id: hudDelegate
                    required property string cardId
                    required property string title
                    required property string description
                    required property string source
                    required property string qmlUrl
                    required property bool implementedInM3
                    required property real normX
                    required property real normY
                    required property real normW
                    required property real normH
                    required property real cardOpacity
                    required property bool selected

                    property bool isDragging: false

                    objectName: "hudSlot_" + cardId
                    x: normX * videoViewport.width
                    y: normY * videoViewport.height
                    width: Math.max(48, normW * videoViewport.width)
                    height: Math.max(36, normH * videoViewport.height)
                    z: isDragging ? 40 : (selected && layoutController.editing ? 25 : 15)

                    CardHost {
                        anchors.fill: parent
                        cardId: hudDelegate.cardId
                        cardTitle: hudDelegate.title
                        cardDescription: hudDelegate.description
                        cardSource: hudDelegate.source
                        cardQmlUrl: hudDelegate.qmlUrl
                        cardImplemented: hudDelegate.implementedInM3
                        isHud: true
                        cardOpacity: hudDelegate.cardOpacity
                        editing: layoutController.editing
                        selected: hudDelegate.selected
                        dragging: hudDelegate.isDragging
                        dragCoordinateSpace: videoViewport
                        coordText: Math.round(hudDelegate.normX * 100) + "%,"
                                   + Math.round(hudDelegate.normY * 100) + "%  "
                                   + Math.round(hudDelegate.normW * 100) + "×"
                                   + Math.round(hudDelegate.normH * 100) + "%  "
                                   + Math.round(hudDelegate.cardOpacity * 100) + "%"

                        onCardClicked: layoutController.selectHudCard(hudDelegate.cardId)

                        onMoveStarted: {
                            hudDelegate.isDragging = true
                            layoutController.beginHudDrag(hudDelegate.cardId, "move")
                        }
                        onMoveUpdated: function(dx, dy) {
                            layoutController.updateHudDrag(
                                dx, dy, videoViewport.width, videoViewport.height)
                        }
                        onMoveFinished: {
                            hudDelegate.isDragging = false
                            layoutController.finishHudDrag()
                        }

                        onResizeStarted: {
                            hudDelegate.isDragging = true
                            layoutController.beginHudDrag(hudDelegate.cardId, "resize")
                        }
                        onResizeUpdated: function(dx, dy) {
                            layoutController.updateHudDrag(
                                dx, dy, videoViewport.width, videoViewport.height)
                        }
                        onResizeFinished: {
                            hudDelegate.isDragging = false
                            layoutController.finishHudDrag()
                        }

                        onRemoveRequested: layoutController.removeCard(hudDelegate.cardId)
                    }
                }
            }

            // Magnetic snap alignment guides
            Repeater {
                model: layoutController.activeSnapGuides

                delegate: Rectangle {
                    required property var modelData
                    readonly property bool vertical: modelData.orientation === "vertical"
                    readonly property color guideColor: modelData.kind === "sibling" ? Theme.warn : Theme.accent

                    z: 42
                    x: vertical ? Math.round(modelData.pos * videoViewport.width) : 0
                    y: vertical ? 0 : Math.round(modelData.pos * videoViewport.height)
                    width: vertical ? 1 : videoViewport.width
                    height: vertical ? videoViewport.height : 1
                    color: guideColor
                    opacity: 0.85
                }
            }

            // Borderless floating action controls (top-right, normal view only)
            RowLayout {
                visible: !layoutController.editing
                anchors.top: parent.top
                anchors.right: parent.right
                anchors.topMargin: Theme.space3
                anchors.rightMargin: Theme.space3
                z: 45
                spacing: Theme.space2

                // Low-disk badge
                Rectangle {
                    visible: app.diskWarn || app.diskStopped
                    implicitWidth: hudDiskRow.implicitWidth + Theme.space3
                    implicitHeight: Theme.controlHeight
                    radius: Theme.radiusSm
                    color: app.diskStopped
                           ? Qt.rgba(Theme.bad.r, Theme.bad.g, Theme.bad.b, 0.86)
                           : Qt.rgba(Theme.warn.r, Theme.warn.g, Theme.warn.b, 0.82)

                    RowLayout {
                        id: hudDiskRow
                        anchors.centerIn: parent
                        spacing: Theme.space1

                        LineIcon {
                            name: "alert"
                            width: 12
                            height: 12
                            color: "#0b0d11"
                        }

                        Label {
                            text: app.diskStopped
                                  ? "存储不足停录"
                                  : ("剩余 " + app.diskFreeMib + " MiB")
                            color: "#0b0d11"
                            font.pixelSize: Theme.smallSize
                            font.family: app.diskStopped ? Theme.fontSans : Theme.fontMono
                            font.bold: true
                        }
                    }
                }

                // Record toggle
                Rectangle {
                    implicitWidth: hudRecRow.implicitWidth + Theme.space3 + 4
                    implicitHeight: Theme.controlHeight
                    radius: Theme.radiusSm
                    opacity: root.linkActive ? 1.0 : 0.45
                    color: app.recordActive
                           ? Qt.rgba(Theme.bad.r, Theme.bad.g, Theme.bad.b, 0.34)
                           : (hudRecMouse.containsMouse ? Qt.rgba(0.14, 0.17, 0.22, 0.88)
                                                        : Qt.rgba(0.05, 0.06, 0.09, 0.72))

                    RowLayout {
                        id: hudRecRow
                        anchors.centerIn: parent
                        spacing: Theme.space1 + 2

                        LineIcon {
                            name: app.recordActive ? "stop-record" : "record"
                            width: 13
                            height: 13
                            color: app.recordActive ? Theme.bad : Theme.textSecondary
                        }

                        Label {
                            text: app.recordActive ? "停止" : "内录"
                            color: Theme.text
                            font.pixelSize: Theme.smallSize
                            font.weight: app.recordActive ? Font.DemiBold : Font.Normal
                        }
                    }

                    MouseArea {
                        id: hudRecMouse
                        anchors.fill: parent
                        enabled: root.linkActive
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: app.toggleRecord()
                    }
                }

                // Fullscreen toggle
                Rectangle {
                    implicitWidth: Theme.controlHeight
                    implicitHeight: Theme.controlHeight
                    radius: Theme.radiusSm
                    color: hudFsMouse.containsMouse ? Qt.rgba(0.14, 0.17, 0.22, 0.88)
                                                    : Qt.rgba(0.05, 0.06, 0.09, 0.72)

                    LineIcon {
                        anchors.centerIn: parent
                        name: layoutController.windowMode === "borderless_fullscreen"
                              ? "exit-fullscreen"
                              : "fullscreen"
                        width: 14
                        height: 14
                        color: hudFsMouse.containsMouse ? Theme.text : Theme.textSecondary
                    }

                    MouseArea {
                        id: hudFsMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: layoutController.toggleFullscreen()
                    }
                }

                // Settings trigger
                Rectangle {
                    implicitWidth: hudSetRow.implicitWidth + Theme.space3 + 4
                    implicitHeight: Theme.controlHeight
                    radius: Theme.radiusSm
                    color: hudSetMouse.containsMouse ? Qt.rgba(0.14, 0.17, 0.22, 0.90)
                                                     : Qt.rgba(0.05, 0.06, 0.09, 0.72)

                    RowLayout {
                        id: hudSetRow
                        anchors.centerIn: parent
                        spacing: Theme.space1 + 2

                        LineIcon {
                            name: "settings"
                            width: 13
                            height: 13
                            color: hudSetMouse.containsMouse ? Theme.text : Theme.textSecondary
                        }

                        Label {
                            text: "设置"
                            color: Theme.text
                            font.pixelSize: Theme.smallSize
                        }
                    }

                    MouseArea {
                        id: hudSetMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: app.openSettings("layout")
                    }
                }
            }
        }
    }
}
