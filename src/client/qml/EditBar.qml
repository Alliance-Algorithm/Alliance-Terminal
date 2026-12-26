import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "."

Rectangle {
    id: root
    signal openAddCardRequested()

    implicitHeight: Theme.barHeight
    color: Theme.panel

    readonly property bool isHud: layoutController.canvasMode === "hud"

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

        // Quiet editing status indicator
        RowLayout {
            spacing: Theme.space1 + 2

            Rectangle {
                Layout.preferredWidth: 6
                Layout.preferredHeight: 6
                radius: 3
                color: Theme.warn
            }

            Label {
                text: "布局编辑"
                color: Theme.text
                font.pixelSize: Theme.smallSize
                font.weight: Font.DemiBold
            }

            Label {
                visible: layoutController.dirty
                text: "· 未保存"
                color: Theme.warn
                font.pixelSize: Theme.smallSize
            }
        }

        Rectangle {
            Layout.preferredWidth: 1
            Layout.preferredHeight: 14
            color: Theme.divider
        }

        // Grid collision mode segmented control (borderless recessed track)
        RowLayout {
            visible: !root.isHud
            spacing: Theme.space2

            Label {
                text: "碰撞"
                color: Theme.muted
                font.pixelSize: Theme.smallSize
            }

            Rectangle {
                implicitWidth: colRow.implicitWidth + Theme.space1
                implicitHeight: Theme.controlHeight
                radius: Theme.radiusSm
                color: Theme.surface

                RowLayout {
                    id: colRow
                    anchors.centerIn: parent
                    spacing: 2

                    Repeater {
                        model: [
                            { key: "push", label: "挤开" },
                            { key: "swap", label: "互换" },
                            { key: "block", label: "锁定" }
                        ]
                        delegate: Rectangle {
                            required property var modelData
                            readonly property bool active: layoutController.collisionMode === modelData.key
                            implicitWidth: modeTxt.implicitWidth + Theme.space3
                            implicitHeight: Theme.controlHeight - 4
                            radius: Theme.radiusSm - 1
                            color: active
                                   ? Theme.panelActive
                                   : (colBtnArea.containsMouse ? Theme.panelAlt : "transparent")

                            Label {
                                id: modeTxt
                                anchors.centerIn: parent
                                text: modelData.label
                                color: active ? Theme.text : Theme.muted
                                font.pixelSize: Theme.smallSize
                                font.weight: active ? Font.Medium : Font.Normal
                            }

                            MouseArea {
                                id: colBtnArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: layoutController.collisionMode = modelData.key
                            }
                        }
                    }
                }
            }
        }

        // HUD selected-card opacity & geometry controls
        RowLayout {
            visible: root.isHud
            spacing: Theme.space2

            Label {
                text: layoutController.selectedHudCardId.length > 0
                      ? layoutController.selectedHudCardTitle
                      : "点击任意卡片调节不透明度"
                color: layoutController.selectedHudCardId.length > 0 ? Theme.text : Theme.muted
                font.pixelSize: Theme.smallSize
                font.weight: layoutController.selectedHudCardId.length > 0 ? Font.Medium : Font.Normal
            }

            Label {
                visible: layoutController.selectedHudCardId.length > 0
                text: "不透明度"
                color: Theme.muted
                font.pixelSize: Theme.smallSize
            }

            Slider {
                id: opacitySlider
                visible: layoutController.selectedHudCardId.length > 0
                implicitWidth: 112
                implicitHeight: 20
                from: 0.25
                to: 1.0
                stepSize: 0.01
                value: layoutController.selectedHudOpacity
                onMoved: {
                    if (layoutController.selectedHudCardId.length > 0) {
                        layoutController.setHudCardOpacity(layoutController.selectedHudCardId, value)
                    }
                }

                background: Rectangle {
                    x: opacitySlider.leftPadding
                    y: opacitySlider.topPadding + opacitySlider.availableHeight / 2 - height / 2
                    width: opacitySlider.availableWidth
                    height: 3
                    radius: 1.5
                    color: Theme.panelHover

                    Rectangle {
                        width: opacitySlider.visualPosition * parent.width
                        height: parent.height
                        radius: 1.5
                        color: Theme.accent
                    }
                }

                handle: Rectangle {
                    x: opacitySlider.leftPadding
                       + opacitySlider.visualPosition * (opacitySlider.availableWidth - width)
                    y: opacitySlider.topPadding + opacitySlider.availableHeight / 2 - height / 2
                    width: 12
                    height: 12
                    radius: 6
                    color: opacitySlider.pressed ? Theme.text : Theme.accent
                }
            }

            Label {
                visible: layoutController.selectedHudCardId.length > 0
                text: Math.round(layoutController.selectedHudOpacity * 100) + "%"
                color: Theme.text
                font.pixelSize: Theme.smallSize
                font.family: Theme.fontMono
                font.weight: Font.Medium
            }

            Label {
                visible: layoutController.selectedHudSummary.length > 0
                text: layoutController.selectedHudSummary
                color: Theme.subtle
                font.pixelSize: Theme.microSize
                font.family: Theme.fontMono
            }
        }

        Item { Layout.fillWidth: true }

        // Action cluster
        RowLayout {
            spacing: Theme.space2

            // Add card
            Rectangle {
                implicitWidth: addRow.implicitWidth + Theme.space3 + 4
                implicitHeight: Theme.controlHeight
                radius: Theme.radiusSm
                color: addMouse.containsMouse ? Theme.panelHover : Theme.panelAlt

                RowLayout {
                    id: addRow
                    anchors.centerIn: parent
                    spacing: Theme.space1 + 2

                    LineIcon {
                        name: "plus"
                        width: 12
                        height: 12
                        color: Theme.textSecondary
                    }

                    Label {
                        text: "添加卡片"
                        color: Theme.text
                        font.pixelSize: Theme.smallSize
                    }

                    Label {
                        text: String(layoutController.availableCards.length)
                        color: layoutController.availableCards.length > 0 ? Theme.accent : Theme.subtle
                        font.pixelSize: Theme.microSize
                        font.family: Theme.fontMono
                        font.bold: true
                    }
                }

                MouseArea {
                    id: addMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.openAddCardRequested()
                }
            }

            // Restore default active canvas
            Rectangle {
                implicitWidth: rstRow.implicitWidth + Theme.space3
                implicitHeight: Theme.controlHeight
                radius: Theme.radiusSm
                color: rstMouse.containsMouse ? Theme.panelHover : "transparent"

                RowLayout {
                    id: rstRow
                    anchors.centerIn: parent
                    spacing: Theme.space1 + 2

                    LineIcon {
                        name: "reset"
                        width: 12
                        height: 12
                        color: rstMouse.containsMouse ? Theme.text : Theme.muted
                    }

                    Label {
                        text: "恢复默认"
                        color: rstMouse.containsMouse ? Theme.text : Theme.muted
                        font.pixelSize: Theme.smallSize
                    }
                }

                MouseArea {
                    id: rstMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: layoutController.restoreDefaultActiveCanvas()
                }
            }

            // Cancel draft changes
            Rectangle {
                implicitWidth: cancelLbl.implicitWidth + Theme.space3 + 4
                implicitHeight: Theme.controlHeight
                radius: Theme.radiusSm
                color: cancelMouse.containsMouse
                       ? Qt.rgba(Theme.bad.r, Theme.bad.g, Theme.bad.b, 0.16)
                       : "transparent"

                Label {
                    id: cancelLbl
                    anchors.centerIn: parent
                    text: "放弃"
                    color: cancelMouse.containsMouse ? Theme.bad : Theme.muted
                    font.pixelSize: Theme.smallSize
                }

                MouseArea {
                    id: cancelMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: layoutController.cancelEditMode()
                }
            }

            // Save & lock (single primary CTA in the edit bar)
            Rectangle {
                implicitWidth: saveRow.implicitWidth + Theme.space4
                implicitHeight: Theme.controlHeight
                radius: Theme.radiusSm
                color: saveMouse.containsMouse ? Theme.accentHover : Theme.accent

                RowLayout {
                    id: saveRow
                    anchors.centerIn: parent
                    spacing: Theme.space1 + 2

                    LineIcon {
                        name: "check"
                        width: 12
                        height: 12
                        strokeWidth: 1.8
                        color: "#07111c"
                    }

                    Label {
                        text: "保存布局"
                        color: "#07111c"
                        font.pixelSize: Theme.smallSize
                        font.weight: Font.DemiBold
                    }
                }

                MouseArea {
                    id: saveMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: layoutController.saveEditMode()
                }
            }
        }
    }
}
