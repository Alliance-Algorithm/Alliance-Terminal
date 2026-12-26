import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "."

ApplicationWindow {
    id: root
    width: 1200
    height: 700
    minimumWidth: 1024
    minimumHeight: 600
    visible: true
    title: "Alliance-Terminal"
    color: layoutController.canvasMode === "hud" ? "#000000" : Theme.background

    property bool diskAlertVisible: false
    property bool diskAlertStopped: false
    property double diskAlertFreeMib: 0

    onClosing: function(close) {
        close.accepted = false
        app.requestCloseMainWindow()
    }

    Shortcut {
        sequence: "F11"
        context: Qt.ApplicationShortcut
        onActivated: layoutController.toggleFullscreen()
    }

    Shortcut {
        sequence: "Ctrl+,"
        context: Qt.ApplicationShortcut
        onActivated: app.openSettings("layout")
    }

    Shortcut {
        sequence: "Escape"
        context: Qt.ApplicationShortcut
        onActivated: {
            if (diskAlertVisible) {
                diskAlertVisible = false
            } else if (addCardModal.open) {
                addCardModal.open = false
            } else if (app.settingsOpen) {
                app.closeSettings()
            } else if (layoutController.windowMode === "borderless_fullscreen" && !layoutController.editing) {
                layoutController.windowMode = "windowed"
            }
        }
    }

    Connections {
        target: app
        function onToastRequested(message, tone) {
            toastOverlay.show(message, tone)
        }
        function onDiskAlertRaised(stopped, freeMib) {
            root.diskAlertStopped = stopped
            root.diskAlertFreeMib = freeMib
            root.diskAlertVisible = true
        }
    }

    Connections {
        target: layoutController
        function onToastRequested(message, tone) {
            toastOverlay.show(message, tone)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        TopBar {
            Layout.fillWidth: true
            visible: layoutController.canvasMode === "grid"
        }

        EditBar {
            Layout.fillWidth: true
            visible: layoutController.editing && layoutController.canvasMode === "grid"
            onOpenAddCardRequested: addCardModal.open = true
        }

        // Single active canvas loader ensures only one VideoOutput binds videoController.videoSink
        Loader {
            id: canvasLoader
            Layout.fillWidth: true
            Layout.fillHeight: true
            source: layoutController.canvasMode === "hud" ? "qrc:/HudCanvas.qml" : "qrc:/GridCanvas.qml"

            Connections {
                target: canvasLoader.item
                ignoreUnknownSignals: true
                function onOpenAddCardRequested() {
                    addCardModal.open = true
                }
            }
        }
    }

    AddCardModal {
        id: addCardModal
    }

    SettingsModal {
        id: settingsModal
    }

    // Low-disk warning / forced-stop modal alert
    Item {
        anchors.fill: parent
        visible: root.diskAlertVisible
        z: 150

        Rectangle {
            anchors.fill: parent
            color: Qt.rgba(0, 0, 0, 0.62)
            MouseArea {
                anchors.fill: parent
                onPressed: function(mouse) { mouse.accepted = true }
            }
        }

        Rectangle {
            width: Math.min(420, parent.width - Theme.space6 * 2)
            implicitHeight: diskCol.implicitHeight + Theme.space5 * 2
            anchors.centerIn: parent
            radius: Theme.radiusLg
            color: Theme.panel
            border.color: Theme.borderStrong
            border.width: 1
            clip: true

            // Top semantic status bar
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 3
                color: root.diskAlertStopped ? Theme.bad : Theme.warn
            }

            ColumnLayout {
                id: diskCol
                anchors.fill: parent
                anchors.margins: Theme.space5
                spacing: Theme.space3

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space2

                    LineIcon {
                        name: "alert"
                        width: 16
                        height: 16
                        color: root.diskAlertStopped ? Theme.bad : Theme.warn
                    }

                    Label {
                        Layout.fillWidth: true
                        text: root.diskAlertStopped ? "存储不足，已停止内录" : "录制目录剩余空间偏低"
                        color: Theme.text
                        font.pixelSize: Theme.titleSize
                        font.weight: Font.DemiBold
                        wrapMode: Text.WordWrap
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: diskMetricRow.implicitHeight + Theme.space3
                    radius: Theme.radiusSm
                    color: Theme.surface

                    RowLayout {
                        id: diskMetricRow
                        anchors.fill: parent
                        anchors.leftMargin: Theme.space3
                        anchors.rightMargin: Theme.space3
                        anchors.topMargin: Theme.space2
                        anchors.bottomMargin: Theme.space2

                        Label {
                            text: "当前可用空间"
                            color: Theme.muted
                            font.pixelSize: Theme.smallSize
                        }
                        Item { Layout.fillWidth: true }
                        Label {
                            text: Math.round(root.diskAlertFreeMib) + " MiB"
                            color: root.diskAlertStopped ? Theme.bad : Theme.warn
                            font.pixelSize: Theme.bodySize
                            font.family: Theme.fontMono
                            font.bold: true
                        }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    text: root.diskAlertStopped
                          ? "已触发存储保护并安全结束当前录制会话，请清理历史录制文件后再开启内录。"
                          : "请及时清理历史录制文件，以免触及下限导致自动停录。"
                    color: Theme.muted
                    font.pixelSize: Theme.smallSize
                    wrapMode: Text.WordWrap
                }

                RowLayout {
                    Layout.fillWidth: true
                    Item { Layout.fillWidth: true }
                    Rectangle {
                        implicitWidth: ackLbl.implicitWidth + Theme.space6
                        implicitHeight: Theme.controlHeightLg
                        radius: Theme.radiusSm
                        color: ackMouse.containsMouse ? Theme.panelHover : Theme.panelAlt

                        Label {
                            id: ackLbl
                            anchors.centerIn: parent
                            text: "知道了"
                            color: Theme.text
                            font.pixelSize: Theme.smallSize
                            font.weight: Font.Medium
                        }

                        MouseArea {
                            id: ackMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.diskAlertVisible = false
                        }
                    }
                }
            }
        }
    }

    ToastOverlay {
        id: toastOverlay
    }
}
