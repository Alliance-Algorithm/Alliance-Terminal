import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "."

Rectangle {
    property string label: ""
    property string value: ""
    property color tone: Theme.muted

    height: 28
    implicitWidth: row.implicitWidth + 20
    radius: 6
    color: Qt.rgba(tone.r, tone.g, tone.b, 0.14)
    border.color: tone

    RowLayout {
        id: row
        anchors.centerIn: parent
        spacing: 6

        Label {
            text: label
            color: Theme.muted
            font.pixelSize: Theme.smallSize
        }
        Label {
            text: value
            color: tone
            font.pixelSize: Theme.smallSize
            font.bold: true
        }
    }
}
