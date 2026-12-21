import QtQuick
import "."

Canvas {
    id: root

    property int buffType: 0
    property color iconColor: Theme.text

    width: 14
    height: 14

    onBuffTypeChanged: requestPaint()
    onIconColorChanged: requestPaint()

    onPaint: {
        var ctx = getContext("2d")
        ctx.reset()
        ctx.strokeStyle = root.iconColor
        ctx.fillStyle = root.iconColor
        ctx.lineWidth = 1.5
        ctx.lineCap = "round"
        ctx.lineJoin = "round"

        var w = width
        var h = height

        if (buffType === 1) {
            // Attack: sword
            ctx.beginPath()
            ctx.moveTo(w * 0.2, h * 0.8)
            ctx.lineTo(w * 0.82, h * 0.18)
            ctx.moveTo(w * 0.25, h * 0.58)
            ctx.lineTo(w * 0.42, h * 0.75)
            ctx.stroke()
        } else if (buffType === 2) {
            // Defense: shield
            ctx.beginPath()
            ctx.moveTo(w * 0.5, h * 0.14)
            ctx.lineTo(w * 0.82, h * 0.28)
            ctx.lineTo(w * 0.76, h * 0.65)
            ctx.lineTo(w * 0.5, h * 0.88)
            ctx.lineTo(w * 0.24, h * 0.65)
            ctx.lineTo(w * 0.18, h * 0.28)
            ctx.closePath()
            ctx.stroke()
        } else if (buffType === 3) {
            // Heat cooldown: thermometer
            ctx.beginPath()
            ctx.moveTo(w * 0.5, h * 0.18)
            ctx.lineTo(w * 0.5, h * 0.65)
            ctx.stroke()
            ctx.beginPath()
            ctx.arc(w * 0.5, h * 0.74, w * 0.16, 0, Math.PI * 2, false)
            ctx.fill()
        } else if (buffType === 4) {
            // Chassis power: lightning bolt
            ctx.beginPath()
            ctx.moveTo(w * 0.58, h * 0.12)
            ctx.lineTo(w * 0.28, h * 0.54)
            ctx.lineTo(w * 0.52, h * 0.54)
            ctx.lineTo(w * 0.42, h * 0.88)
            ctx.lineTo(w * 0.74, h * 0.44)
            ctx.lineTo(w * 0.5, h * 0.44)
            ctx.closePath()
            ctx.fill()
        } else if (buffType === 5) {
            // Healing: plus cross
            ctx.beginPath()
            ctx.moveTo(w * 0.5, h * 0.18)
            ctx.lineTo(w * 0.5, h * 0.82)
            ctx.moveTo(w * 0.18, h * 0.5)
            ctx.lineTo(w * 0.82, h * 0.5)
            ctx.stroke()
        } else if (buffType === 6) {
            // Ammo exchange: magazine
            ctx.strokeRect(w * 0.24, h * 0.2, w * 0.52, h * 0.62)
            ctx.beginPath()
            ctx.moveTo(w * 0.36, h * 0.38)
            ctx.lineTo(w * 0.64, h * 0.38)
            ctx.moveTo(w * 0.36, h * 0.58)
            ctx.lineTo(w * 0.64, h * 0.58)
            ctx.stroke()
        } else if (buffType === 7) {
            // Terrain crossing: slope
            ctx.beginPath()
            ctx.moveTo(w * 0.14, h * 0.78)
            ctx.lineTo(w * 0.48, h * 0.32)
            ctx.lineTo(w * 0.86, h * 0.78)
            ctx.stroke()
        } else {
            // Fallback dot
            ctx.beginPath()
            ctx.arc(w * 0.5, h * 0.5, w * 0.22, 0, Math.PI * 2, false)
            ctx.fill()
        }
    }
}
