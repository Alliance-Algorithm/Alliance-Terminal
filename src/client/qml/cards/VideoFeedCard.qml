import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtMultimedia
import ".."

Item {
    id: root
    property string cardId: "video-feed"
    property string cardTitle: "第一视角图传"
    property string cardDescription: ""
    property bool isHud: false
    property bool editing: false

    Rectangle {
        anchors.fill: parent
        color: "#06080c"
    }

    // Strict 16:9 centered viewport inside the card slot (borderless matte edge)
    Item {
        id: slot16x9
        readonly property real maxW: Math.max(1, root.width - Theme.space2)
        readonly property real maxH: Math.max(1, root.height - Theme.space2)
        readonly property real fitW: Math.min(maxW, maxH * 16.0 / 9.0)
        width: fitW
        height: fitW * 9.0 / 16.0
        anchors.centerIn: parent
        clip: true

        Rectangle {
            anchors.fill: parent
            color: "#000000"
        }

        VideoOutput {
            id: gridVideoOut
            anchors.fill: parent
            fillMode: VideoOutput.PreserveAspectFit
            rotation: videoController.rotationDeg

            Component.onCompleted: {
                videoController.videoSink = gridVideoOut.videoSink
            }
            Component.onDestruction: {
                if (videoController.videoSink === gridVideoOut.videoSink) {
                    videoController.videoSink = null
                }
            }
        }

        // Minimalist standby state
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

        // Top-left borderless live telemetry chip
        Rectangle {
            visible: videoController.framesDecoded > 0
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.margins: Theme.space2
            implicitWidth: statLbl.implicitWidth + Theme.space3 + 4
            implicitHeight: Theme.badgeHeight
            radius: Theme.radiusSm
            color: Qt.rgba(0.04, 0.05, 0.07, 0.74)

            Label {
                id: statLbl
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

        // Top-right borderless 180-deg rotation chip (hidden while editing)
        Rectangle {
            visible: !root.editing
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: Theme.space2
            implicitWidth: rotRow.implicitWidth + Theme.space3
            implicitHeight: Theme.badgeHeight
            radius: Theme.radiusSm
            color: rotBtnMouse.containsMouse
                   ? Qt.rgba(0.14, 0.17, 0.22, 0.88)
                   : Qt.rgba(0.04, 0.05, 0.07, 0.70)

            RowLayout {
                id: rotRow
                anchors.centerIn: parent
                spacing: Theme.space1

                LineIcon {
                    name: "rotate"
                    width: 11
                    height: 11
                    color: rotBtnMouse.containsMouse ? Theme.text : Theme.muted
                }

                Label {
                    text: layoutController.videoRotationDeg + "°"
                    color: rotBtnMouse.containsMouse ? Theme.text : Theme.muted
                    font.pixelSize: Theme.microSize
                    font.family: Theme.fontMono
                }
            }

            MouseArea {
                id: rotBtnMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: layoutController.toggleVideoRotation()
            }
        }
    }
}
