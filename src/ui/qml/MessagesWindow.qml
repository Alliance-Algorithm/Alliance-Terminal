import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "."

Window {
    id: root
    width: 820
    height: 580
    minimumWidth: 640
    minimumHeight: 420
    visible: app.messagesWindowVisible
    color: Theme.background
    title: qsTr("Alliance Terminal - 下行消息")

    onClosing: function(close) {
        close.accepted = false
        app.messagesWindowVisible = false
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 14
        spacing: 12

        // Left: decoded message content
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: Theme.panel
            radius: Theme.radius
            border.color: Theme.panelBorder

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 12
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10

                    Label {
                        text: app.selectedTopicName
                        color: Theme.text
                        font.pixelSize: 16
                        font.bold: true
                    }
                    Label {
                        text: "#" + app.selectedTopicId
                        color: Theme.muted
                        font.pixelSize: Theme.smallSize
                    }
                    Item { Layout.fillWidth: true }
                    Label {
                        text: app.selectedTopicMeta
                        color: Theme.muted
                        font.pixelSize: Theme.smallSize
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    height: 1
                    color: Theme.panelBorder
                }

                ScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true

                    TextArea {
                        readOnly: true
                        selectByMouse: true
                        wrapMode: TextEdit.WrapAnywhere
                        text: app.selectedTopicText
                        color: Theme.text
                        font.family: "monospace"
                        font.pixelSize: 13
                        background: null
                    }
                }
            }
        }

        // Right: 23 downlink topics sidebar
        Rectangle {
            Layout.preferredWidth: 260
            Layout.fillHeight: true
            color: Theme.panel
            radius: Theme.radius
            border.color: Theme.panelBorder

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 8
                spacing: 6

                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 4
                    Layout.rightMargin: 4

                    Label {
                        text: qsTr("下行 Topic (23)")
                        color: Theme.text
                        font.pixelSize: Theme.bodySize
                        font.bold: true
                    }
                    Item { Layout.fillWidth: true }
                    Label {
                        text: app.activeChannels + "/" + app.downlinkTopics.length
                        color: Theme.muted
                        font.pixelSize: Theme.smallSize
                    }
                }

                ListView {
                    id: topicList
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 4
                    model: app.downlinkTopics

                    ScrollBar.vertical: ScrollBar {}

                    delegate: Rectangle {
                        required property var modelData
                        readonly property bool selected: modelData.id === app.selectedTopicId
                        readonly property bool hasData: modelData.hasData === true
                        width: topicList.width - 6
                        height: 32
                        radius: 6
                        color: selected
                               ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.2)
                               : Theme.panelAlt
                        border.color: selected ? Theme.accent : Theme.panelBorder

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 8
                            anchors.rightMargin: 8
                            spacing: 6

                            Rectangle {
                                width: 7
                                height: 7
                                radius: 4
                                color: hasData ? Theme.good : Theme.subtle
                            }

                            Label {
                                Layout.fillWidth: true
                                text: modelData.name
                                color: selected || hasData ? Theme.text : Theme.muted
                                font.pixelSize: Theme.smallSize
                                font.bold: selected
                                elide: Text.ElideRight
                            }

                            Label {
                                text: hasData ? String(modelData.updates) : "--"
                                color: hasData ? Theme.muted : Theme.subtle
                                font.pixelSize: 10
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: app.selectedTopicId = modelData.id
                        }
                    }
                }
            }
        }
    }
}
