import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "."

// In-window card picker modal invoked from EditBar.
Item {
    id: root
    property bool open: false
    anchors.fill: parent
    visible: open
    z: 105

    Rectangle {
        anchors.fill: parent
        color: Qt.rgba(0, 0, 0, 0.58)

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onClicked: root.open = false
        }
    }

    Rectangle {
        width: Math.min(500, parent.width - Theme.space6 * 2)
        height: Math.min(432, parent.height - Theme.space6 * 2)
        anchors.centerIn: parent
        radius: Theme.radiusLg
        color: Theme.panel
        border.color: Theme.borderStrong
        border.width: 1
        clip: true

        MouseArea {
            anchors.fill: parent
            onPressed: function(mouse) { mouse.accepted = true }
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Header (48px)
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 48
                color: Theme.surface

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: Theme.divider
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.space4
                    anchors.rightMargin: Theme.space3
                    spacing: Theme.space2

                    Label {
                        text: "添加卡片"
                        color: Theme.text
                        font.pixelSize: Theme.titleSize
                        font.weight: Font.DemiBold
                    }

                    Rectangle {
                        implicitWidth: modeTag.implicitWidth + Theme.space2 + 4
                        implicitHeight: 20
                        radius: Theme.radiusSm
                        color: Theme.panelAlt

                        Label {
                            id: modeTag
                            anchors.centerIn: parent
                            text: layoutController.canvasMode === "hud" ? "16:9 HUD" : "24×14 网格"
                            color: Theme.muted
                            font.pixelSize: Theme.microSize
                            font.family: Theme.fontMono
                        }
                    }

                    Item { Layout.fillWidth: true }

                    Rectangle {
                        Layout.preferredWidth: Theme.controlHeight
                        Layout.preferredHeight: Theme.controlHeight
                        radius: Theme.radiusSm
                        color: closeAddMouse.containsMouse ? Theme.panelHover : "transparent"

                        LineIcon {
                            anchors.centerIn: parent
                            name: "close"
                            width: 13
                            height: 13
                            color: closeAddMouse.containsMouse ? Theme.text : Theme.muted
                        }

                        MouseArea {
                            id: closeAddMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.open = false
                        }
                    }
                }
            }

            ScrollView {
                id: listScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: availableWidth

                ColumnLayout {
                    width: listScroll.availableWidth
                    spacing: Theme.space2

                    Item { Layout.preferredHeight: Theme.space2 }

                    Label {
                        visible: layoutController.availableCards.length === 0
                        Layout.fillWidth: true
                        Layout.margins: Theme.space6
                        horizontalAlignment: Text.AlignHCenter
                        text: "当前画板已摆放全部可用卡片"
                        color: Theme.muted
                        font.pixelSize: Theme.bodySize
                    }

                    Repeater {
                        model: layoutController.availableCards
                        delegate: Rectangle {
                            required property var modelData
                            Layout.fillWidth: true
                            Layout.leftMargin: Theme.space4
                            Layout.rightMargin: Theme.space4
                            implicitHeight: rowCard.implicitHeight + Theme.space3 * 2
                            radius: Theme.radius
                            color: Theme.panelAlt

                            RowLayout {
                                id: rowCard
                                anchors.fill: parent
                                anchors.margins: Theme.space3
                                spacing: Theme.space3

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: Theme.space1

                                    RowLayout {
                                        spacing: Theme.space2
                                        Label {
                                            text: modelData.title
                                            color: Theme.text
                                            font.pixelSize: Theme.bodySize
                                            font.weight: Font.Medium
                                        }
                                        Label {
                                            text: layoutController.canvasMode === "hud"
                                                  ? ("≥ " + Math.round(modelData.minNormW * 100) + "%×"
                                                     + Math.round(modelData.minNormH * 100) + "%")
                                                  : ("≥ " + modelData.minCols + "×" + modelData.minRows)
                                            color: Theme.subtle
                                            font.pixelSize: Theme.microSize
                                            font.family: Theme.fontMono
                                        }
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        text: modelData.description
                                        color: Theme.muted
                                        font.pixelSize: Theme.smallSize
                                        wrapMode: Text.WordWrap
                                    }
                                }

                                Rectangle {
                                    implicitWidth: addItRow.implicitWidth + Theme.space3 + 4
                                    implicitHeight: Theme.controlHeight
                                    radius: Theme.radiusSm
                                    color: addItMouse.containsMouse ? Theme.accentHover : Theme.accent

                                    RowLayout {
                                        id: addItRow
                                        anchors.centerIn: parent
                                        spacing: Theme.space1

                                        LineIcon {
                                            name: "plus"
                                            width: 11
                                            height: 11
                                            strokeWidth: 1.8
                                            color: "#07111c"
                                        }

                                        Label {
                                            text: "添加"
                                            color: "#07111c"
                                            font.pixelSize: Theme.smallSize
                                            font.weight: Font.DemiBold
                                        }
                                    }

                                    MouseArea {
                                        id: addItMouse
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            if (layoutController.addCard(modelData.id)) {
                                                root.open = false
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                    Item { Layout.preferredHeight: Theme.space3 }
                }
            }
        }
    }
}
