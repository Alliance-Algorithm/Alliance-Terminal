import QtQuick
import "."

// Minimal monochrome geometric line icons on a unified 16x16 stroke grid.
Item {
    id: root

    property string name: ""
    property color color: Theme.muted
    property real strokeWidth: 1.5
    property real size: 14

    implicitWidth: size
    implicitHeight: size

    onNameChanged: iconCanvas.requestPaint()
    onColorChanged: iconCanvas.requestPaint()
    onStrokeWidthChanged: iconCanvas.requestPaint()
    onWidthChanged: iconCanvas.requestPaint()
    onHeightChanged: iconCanvas.requestPaint()

    Canvas {
        id: iconCanvas
        anchors.fill: parent
        antialiasing: true

        Component.onCompleted: requestPaint()

        onPaint: {
            var ctx = getContext("2d")
            ctx.reset()
            if (width <= 0 || height <= 0 || root.name.length === 0) {
                return
            }

            var sx = width / 16.0
            var sy = height / 16.0
            ctx.save()
            ctx.scale(sx, sy)
            ctx.strokeStyle = root.color.toString()
            ctx.fillStyle = root.color.toString()
            ctx.lineWidth = root.strokeWidth
            ctx.lineCap = "round"
            ctx.lineJoin = "round"

            var n = root.name
            if (n === "logo") {
                ctx.beginPath()
                ctx.moveTo(8, 2)
                ctx.lineTo(14, 8)
                ctx.lineTo(8, 14)
                ctx.lineTo(2, 8)
                ctx.closePath()
                ctx.stroke()
                ctx.beginPath()
                ctx.arc(8, 8, 1.6, 0, Math.PI * 2)
                ctx.fill()
            } else if (n === "close") {
                ctx.beginPath()
                ctx.moveTo(4, 4)
                ctx.lineTo(12, 12)
                ctx.moveTo(12, 4)
                ctx.lineTo(4, 12)
                ctx.stroke()
            } else if (n === "plus") {
                ctx.beginPath()
                ctx.moveTo(8, 3.5)
                ctx.lineTo(8, 12.5)
                ctx.moveTo(3.5, 8)
                ctx.lineTo(12.5, 8)
                ctx.stroke()
            } else if (n === "settings" || n === "sliders") {
                // Three minimalist horizontal slider tracks with knobs
                ctx.beginPath()
                ctx.moveTo(2.5, 4)
                ctx.lineTo(4.5, 4)
                ctx.moveTo(8.5, 4)
                ctx.lineTo(13.5, 4)
                ctx.moveTo(2.5, 8)
                ctx.lineTo(8.5, 8)
                ctx.moveTo(12.5, 8)
                ctx.lineTo(13.5, 8)
                ctx.moveTo(2.5, 12)
                ctx.lineTo(5.5, 12)
                ctx.moveTo(9.5, 12)
                ctx.lineTo(13.5, 12)
                ctx.stroke()
                ctx.beginPath()
                ctx.arc(6.5, 4, 1.8, 0, Math.PI * 2)
                ctx.stroke()
                ctx.beginPath()
                ctx.arc(10.5, 8, 1.8, 0, Math.PI * 2)
                ctx.stroke()
                ctx.beginPath()
                ctx.arc(7.5, 12, 1.8, 0, Math.PI * 2)
                ctx.stroke()
            } else if (n === "fullscreen") {
                ctx.beginPath()
                ctx.moveTo(3, 6)
                ctx.lineTo(3, 3)
                ctx.lineTo(6, 3)
                ctx.moveTo(10, 3)
                ctx.lineTo(13, 3)
                ctx.lineTo(13, 6)
                ctx.moveTo(13, 10)
                ctx.lineTo(13, 13)
                ctx.lineTo(10, 13)
                ctx.moveTo(6, 13)
                ctx.lineTo(3, 13)
                ctx.lineTo(3, 10)
                ctx.stroke()
            } else if (n === "exit-fullscreen") {
                ctx.beginPath()
                ctx.moveTo(6, 3)
                ctx.lineTo(6, 6)
                ctx.lineTo(3, 6)
                ctx.moveTo(10, 3)
                ctx.lineTo(10, 6)
                ctx.lineTo(13, 6)
                ctx.moveTo(10, 13)
                ctx.lineTo(10, 10)
                ctx.lineTo(13, 10)
                ctx.moveTo(6, 13)
                ctx.lineTo(6, 10)
                ctx.lineTo(3, 10)
                ctx.stroke()
            } else if (n === "record") {
                ctx.beginPath()
                ctx.arc(8, 8, 5.5, 0, Math.PI * 2)
                ctx.stroke()
                ctx.beginPath()
                ctx.arc(8, 8, 2.2, 0, Math.PI * 2)
                ctx.fill()
            } else if (n === "stop-record") {
                ctx.beginPath()
                ctx.arc(8, 8, 5.5, 0, Math.PI * 2)
                ctx.stroke()
                ctx.fillRect(5.8, 5.8, 4.4, 4.4)
            } else if (n === "rotate") {
                ctx.beginPath()
                ctx.arc(8, 8, 4.8, -Math.PI * 0.75, Math.PI * 0.85, false)
                ctx.stroke()
                ctx.beginPath()
                ctx.moveTo(10.8, 2.8)
                ctx.lineTo(11.6, 5.6)
                ctx.lineTo(8.8, 5.4)
                ctx.stroke()
            } else if (n === "reset") {
                ctx.beginPath()
                ctx.arc(8, 8, 4.8, -Math.PI * 0.7, Math.PI * 0.9, false)
                ctx.stroke()
                ctx.beginPath()
                ctx.moveTo(3.5, 3.3)
                ctx.lineTo(3.5, 6.4)
                ctx.lineTo(6.6, 6.4)
                ctx.stroke()
            } else if (n === "check") {
                ctx.beginPath()
                ctx.moveTo(3.2, 8.5)
                ctx.lineTo(6.5, 11.8)
                ctx.lineTo(12.8, 4.5)
                ctx.stroke()
            } else if (n === "grid") {
                ctx.strokeRect(2.5, 2.5, 4.4, 4.4)
                ctx.strokeRect(9.1, 2.5, 4.4, 4.4)
                ctx.strokeRect(2.5, 9.1, 4.4, 4.4)
                ctx.strokeRect(9.1, 9.1, 4.4, 4.4)
            } else if (n === "hud") {
                ctx.strokeRect(2, 3.5, 12, 9)
                ctx.beginPath()
                ctx.moveTo(5.5, 5.8)
                ctx.lineTo(10.5, 5.8)
                ctx.moveTo(4, 7.6)
                ctx.lineTo(4, 10.4)
                ctx.moveTo(12, 7.6)
                ctx.lineTo(12, 10.4)
                ctx.stroke()
            } else if (n === "link") {
                ctx.beginPath()
                ctx.moveTo(6.6, 9.4)
                ctx.lineTo(9.4, 6.6)
                ctx.stroke()
                ctx.beginPath()
                ctx.arc(5.4, 10.6, 2.7, Math.PI * 0.25, Math.PI * 1.25)
                ctx.stroke()
                ctx.beginPath()
                ctx.arc(10.6, 5.4, 2.7, -Math.PI * 0.75, Math.PI * 0.25)
                ctx.stroke()
                ctx.beginPath()
                ctx.moveTo(3.5, 8.7)
                ctx.lineTo(5.4, 6.8)
                ctx.moveTo(7.3, 12.5)
                ctx.lineTo(9.2, 10.6)
                ctx.moveTo(6.8, 5.4)
                ctx.lineTo(8.7, 3.5)
                ctx.moveTo(10.6, 9.2)
                ctx.lineTo(12.5, 7.3)
                ctx.stroke()
            } else if (n === "layers") {
                ctx.beginPath()
                ctx.moveTo(8, 2.5)
                ctx.lineTo(13.5, 5.5)
                ctx.lineTo(8, 8.5)
                ctx.lineTo(2.5, 5.5)
                ctx.closePath()
                ctx.stroke()
                ctx.beginPath()
                ctx.moveTo(2.5, 8.5)
                ctx.lineTo(8, 11.5)
                ctx.lineTo(13.5, 8.5)
                ctx.moveTo(2.5, 11.2)
                ctx.lineTo(8, 14.2)
                ctx.lineTo(13.5, 11.2)
                ctx.stroke()
            } else if (n === "edit") {
                ctx.beginPath()
                ctx.moveTo(3, 13)
                ctx.lineTo(5.5, 12.5)
                ctx.lineTo(12.5, 5.5)
                ctx.lineTo(10.5, 3.5)
                ctx.lineTo(3.5, 10.5)
                ctx.closePath()
                ctx.stroke()
            } else if (n === "resize") {
                ctx.beginPath()
                ctx.moveTo(10, 13.5)
                ctx.lineTo(13.5, 10)
                ctx.moveTo(5.5, 13.5)
                ctx.lineTo(13.5, 5.5)
                ctx.stroke()
            } else if (n === "alert") {
                ctx.beginPath()
                ctx.moveTo(8, 2.5)
                ctx.lineTo(14, 13)
                ctx.lineTo(2, 13)
                ctx.closePath()
                ctx.stroke()
                ctx.beginPath()
                ctx.moveTo(8, 6.2)
                ctx.lineTo(8, 9.5)
                ctx.stroke()
                ctx.beginPath()
                ctx.arc(8, 11.2, 0.7, 0, Math.PI * 2)
                ctx.fill()
            } else if (n === "video") {
                ctx.strokeRect(2, 4, 12, 8)
                ctx.beginPath()
                ctx.moveTo(6.2, 8)
                ctx.lineTo(9.8, 8)
                ctx.moveTo(8, 6.2)
                ctx.lineTo(8, 9.8)
                ctx.stroke()
            } else if (n === "signal") {
                ctx.beginPath()
                ctx.moveTo(3.5, 12.5)
                ctx.lineTo(3.5, 9.8)
                ctx.moveTo(8, 12.5)
                ctx.lineTo(8, 6.8)
                ctx.moveTo(12.5, 12.5)
                ctx.lineTo(12.5, 3.5)
                ctx.stroke()
            } else if (n === "window") {
                ctx.strokeRect(2.5, 3.5, 11, 9)
                ctx.beginPath()
                ctx.moveTo(2.5, 6.3)
                ctx.lineTo(13.5, 6.3)
                ctx.stroke()
            } else if (n === "map") {
                ctx.beginPath()
                ctx.moveTo(2.5, 4)
                ctx.lineTo(6, 3)
                ctx.lineTo(10, 4.5)
                ctx.lineTo(13.5, 3.5)
                ctx.lineTo(13.5, 12)
                ctx.lineTo(10, 13)
                ctx.lineTo(6, 11.5)
                ctx.lineTo(2.5, 12.5)
                ctx.closePath()
                ctx.stroke()
                ctx.beginPath()
                ctx.moveTo(6, 3)
                ctx.lineTo(6, 11.5)
                ctx.moveTo(10, 4.5)
                ctx.lineTo(10, 13)
                ctx.stroke()
            }
            ctx.restore()
        }
    }
}
