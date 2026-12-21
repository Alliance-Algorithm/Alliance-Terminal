import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "."

Rectangle {
    id: root

    property var card: ({})
    property color factionColor: Theme.factionBlue

    readonly property int relativeId: card.relativeId !== undefined ? card.relativeId : 0
    readonly property bool isSelf: card.isSelf === true
    readonly property string healthText: card.healthText !== undefined ? card.healthText : "--"
    readonly property string ammoText: card.ammoText !== undefined ? card.ammoText : "--"
    readonly property real ratio: card.ratio !== undefined ? card.ratio : 0.0
    readonly property bool lowHealth: card.lowHealth === true
    readonly property bool destroyed: card.destroyed === true
    readonly property var buffs: card.buffs !== undefined ? card.buffs : []
    readonly property int visibleBuffCount: Math.min(buffs.length, 3)
    readonly property int extraBuffCount: Math.max(0, buffs.length - 3)
    readonly property color barColor: destroyed
                                      ? Theme.destroyed
                                      : lowHealth ? Theme.lowHp : factionColor

    radius: Theme.radius
    color: isSelf ? Qt.rgba(factionColor.r, factionColor.g, factionColor.b, 0.11) : Theme.panel
    border.color: isSelf ? factionColor : Theme.panelBorder
    border.width: isSelf ? 1.5 : 1

    RowLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 10

        // Robot relative ID badge
        Rectangle {
            Layout.preferredWidth: 36
            Layout.preferredHeight: 36
            Layout.alignment: Qt.AlignVCenter
            radius: 6
            color: root.destroyed
                   ? Qt.rgba(Theme.destroyed.r, Theme.destroyed.g, Theme.destroyed.b, 0.35)
                   : Qt.rgba(root.factionColor.r, root.factionColor.g, root.factionColor.b, 0.22)
            border.color: root.destroyed ? Theme.destroyed : root.factionColor
            border.width: 1.5

            Label {
                anchors.centerIn: parent
                text: root.relativeId > 0 ? String(root.relativeId) : "--"
                color: root.destroyed ? Theme.muted : Theme.text
                font.pixelSize: 16
                font.bold: true
            }
        }

        // Main status column
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 4

            // Row 1: HP bar + HP number + ammo
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Rectangle {
                    Layout.fillWidth: true
                    height: 10
                    radius: 5
                    color: "#1b2634"
                    clip: true

                    Rectangle {
                        height: parent.height
                        width: parent.width * Math.max(0.0, Math.min(1.0, root.ratio))
                        radius: 5
                        color: root.barColor
                    }
                }

                Label {
                    Layout.preferredWidth: 44
                    horizontalAlignment: Text.AlignRight
                    text: root.healthText
                    color: root.destroyed
                           ? Theme.muted
                           : root.lowHealth ? Theme.lowHp : Theme.text
                    font.pixelSize: Theme.bodySize
                    font.bold: true
                }

                Rectangle {
                    width: 1
                    height: 12
                    color: Theme.panelBorder
                }

                Label {
                    Layout.preferredWidth: 52
                    horizontalAlignment: Text.AlignRight
                    text: qsTr("弹 ") + root.ammoText
                    color: root.ammoText === "--" ? Theme.subtle : Theme.text
                    font.pixelSize: Theme.smallSize
                }
            }

            // Row 2: Buffs (only shown when buffs exist)
            RowLayout {
                Layout.fillWidth: true
                visible: root.buffs.length > 0
                spacing: 6

                Repeater {
                    model: root.visibleBuffCount

                    delegate: Rectangle {
                        required property int index
                        readonly property var item: root.buffs[index]
                        height: 20
                        implicitWidth: buffRow.implicitWidth + 10
                        radius: 4
                        color: Theme.panelAlt
                        border.color: Theme.panelBorder

                        RowLayout {
                            id: buffRow
                            anchors.centerIn: parent
                            spacing: 4

                            BuffIcon {
                                buffType: item.type !== undefined ? item.type : 0
                                iconColor: root.factionColor
                            }

                            Label {
                                text: item.text !== undefined ? item.text : ""
                                color: Theme.text
                                font.pixelSize: 10
                            }
                        }
                    }
                }

                Rectangle {
                    visible: root.extraBuffCount > 0
                    height: 20
                    implicitWidth: extraLabel.implicitWidth + 10
                    radius: 4
                    color: Theme.panelAlt
                    border.color: Theme.panelBorder

                    Label {
                        id: extraLabel
                        anchors.centerIn: parent
                        text: "+" + root.extraBuffCount
                        color: Theme.muted
                        font.pixelSize: 10
                        font.bold: true
                    }
                }

                Item { Layout.fillWidth: true }
            }
        }
    }
}
