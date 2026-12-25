import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtMultimedia

ApplicationWindow {
    id: root
    width: 1280
    height: 768
    visible: true
    color: "#0b0f14"
    title: "Alliance-Terminal (M2 Video Preview)"

    header: ToolBar {
        background: Rectangle {
            color: "#151c26"
            border.color: "#263242"
            border.width: 1
        }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 12
            anchors.rightMargin: 12
            spacing: 14

            Label {
                text: videoController.videoConnected ? "VIDEO: ONLINE" : "VIDEO: WAITING"
                color: videoController.videoConnected ? "#4ade80" : "#f59e0b"
                font.bold: true
            }

            Label {
                text: "DEC: " + videoController.decoderBackend
                color: "#e2e8f0"
            }

            Label {
                text: videoController.videoWidth > 0
                      ? (videoController.videoWidth + "x" + videoController.videoHeight)
                      : "--x--"
                color: "#cbd5e1"
            }

            Label {
                text: videoController.fps.toFixed(1) + " fps"
                color: "#38bdf8"
                font.bold: true
            }

            Label {
                text: (videoController.bitrateKbps / 1000.0).toFixed(2) + " Mbps"
                color: "#cbd5e1"
            }

            Label {
                text: "Lat p50/p99: " + videoController.latencyP50Ms.toFixed(1) + "/"
                      + videoController.latencyP99Ms.toFixed(1) + " ms"
                color: "#cbd5e1"
            }

            Label {
                text: "Frames: " + videoController.framesDecoded + " (drop " + videoController.framesDropped + ")"
                color: "#94a3b8"
            }

            Label {
                visible: videoController.diskWarning
                text: "LOW DISK"
                color: "#f87171"
                font.bold: true
            }

            Item { Layout.fillWidth: true }

            Button {
                text: "Rotate " + videoController.rotationDeg + "°"
                onClicked: videoController.toggleRotation()
            }

            Button {
                text: videoController.recordActive ? "Stop Record" : "Start Record"
                enabled: videoController.uiConnected
                onClicked: videoController.toggleRecord()
            }
        }
    }

    Item {
        id: stage
        anchors.fill: parent

        // 严格 16:9 居中视口，缩放与 180° 旋转完全由 GPU Scene Graph 完成。
        Item {
            id: viewport
            readonly property real targetAspect: 16.0 / 9.0
            width: stage.width / Math.max(1, stage.height) > targetAspect
                   ? stage.height * targetAspect
                   : stage.width
            height: width / targetAspect
            anchors.centerIn: parent
            clip: true

            Rectangle {
                anchors.fill: parent
                color: "#000000"
            }

            VideoOutput {
                id: videoOut
                anchors.fill: parent
                fillMode: VideoOutput.PreserveAspectFit
                rotation: videoController.rotationDeg
                Component.onCompleted: {
                    videoController.videoSink = videoOut.videoSink
                    console.log("terminal-client M2 preview window ready")
                }
            }

            Connections {
                target: videoController
                property bool loggedFirstFrame: false
                function onStatsChanged() {
                    if (!loggedFirstFrame && videoController.framesDecoded > 0) {
                        loggedFirstFrame = true
                        console.log("terminal-client first frame decoded: backend="
                                    + videoController.decoderBackend + " size="
                                    + videoController.videoWidth + "x" + videoController.videoHeight)
                    }
                }
            }

            Label {
                anchors.centerIn: parent
                visible: videoController.framesDecoded === 0
                text: videoController.videoConnected
                      ? "Connected to video.sock, waiting for HEVC IRAP keyframe..."
                      : "Waiting for terminal-node video.sock..."
                color: "#94a3b8"
                font.pixelSize: 16
            }
        }
    }
}
