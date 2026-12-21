import QtQuick
import QtQuick.Controls
import "."

Item {
    id: root

    property string label: ""
    property string healthText: "--"
    property real ratio: 0.0
    property color ringColor: Theme.factionBlue
    property bool breathing: false
    property bool destroyed: false
    property bool hasData: false

    implicitWidth: 112
    implicitHeight: 62

    readonly property color effectiveColor: destroyed ? Theme.destroyed : ringColor
    property real pulseOpacity: 1.0

    SequentialAnimation {
        running: root.breathing && !root.destroyed
        loops: Animation.Infinite
        onRunningChanged: {
            if (!running) {
                root.pulseOpacity = 1.0
            }
        }
        NumberAnimation {
            target: root
            property: "pulseOpacity"
            from: 1.0
            to: 0.35
            duration: 700
            easing.type: Easing.InOutSine
        }
        NumberAnimation {
            target: root
            property: "pulseOpacity"
            from: 0.35
            to: 1.0
            duration: 700
            easing.type: Easing.InOutSine
        }
    }

    onRatioChanged: canvas.requestPaint()
    onEffectiveColorChanged: canvas.requestPaint()
    onPulseOpacityChanged: canvas.requestPaint()
    onHasDataChanged: canvas.requestPaint()

    Canvas {
        id: canvas
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        width: parent.width
        height: Math.max(36, parent.height - 18)

        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()

        function traceRoundedRect(ctx, x, y, w, h, r) {
            ctx.beginPath()
            ctx.moveTo(x + w / 2, y)
            ctx.lineTo(x + w - r, y)
            ctx.arc(x + w - r, y + r, r, -Math.PI / 2, 0, false)
            ctx.lineTo(x + w, y + h - r)
            ctx.arc(x + w - r, y + h - r, r, 0, Math.PI / 2, false)
            ctx.lineTo(x + r, y + h)
            ctx.arc(x + r, y + h - r, r, Math.PI / 2, Math.PI, false)
            ctx.lineTo(x, y + r)
            ctx.arc(x + r, y + r, r, Math.PI, Math.PI * 1.5, false)
            ctx.closePath()
        }

        function traceRoundedRectProgress(ctx, x, y, w, h, r, frac) {
            var topHalf = w / 2 - r
            var sideH = h - 2 * r
            var fullW = w - 2 * r
            var corner = (Math.PI / 2) * r
            var total = 2 * (fullW + sideH) + 4 * corner
            var rem = total * frac

            ctx.beginPath()
            ctx.moveTo(x + w / 2, y)

            // 1. Top-left straight
            var d = Math.min(rem, topHalf)
            ctx.lineTo(x + w / 2 - d, y)
            rem -= d
            if (rem <= 0) return

            // 2. Top-left corner (counter-clockwise)
            d = Math.min(rem, corner)
            ctx.arc(x + r, y + r, r, -Math.PI / 2, -Math.PI / 2 - d / r, true)
            rem -= d
            if (rem <= 0) return

            // 3. Left straight
            d = Math.min(rem, sideH)
            ctx.lineTo(x, y + r + d)
            rem -= d
            if (rem <= 0) return

            // 4. Bottom-left corner (counter-clockwise)
            d = Math.min(rem, corner)
            ctx.arc(x + r, y + h - r, r, Math.PI, Math.PI - d / r, true)
            rem -= d
            if (rem <= 0) return

            // 5. Bottom straight
            d = Math.min(rem, fullW)
            ctx.lineTo(x + r + d, y + h)
            rem -= d
            if (rem <= 0) return

            // 6. Bottom-right corner (counter-clockwise)
            d = Math.min(rem, corner)
            ctx.arc(x + w - r, y + h - r, r, Math.PI / 2, Math.PI / 2 - d / r, true)
            rem -= d
            if (rem <= 0) return

            // 7. Right straight
            d = Math.min(rem, sideH)
            ctx.lineTo(x + w, y + h - r - d)
            rem -= d
            if (rem <= 0) return

            // 8. Top-right corner (counter-clockwise)
            d = Math.min(rem, corner)
            ctx.arc(x + w - r, y + r, r, 0, -d / r, true)
            rem -= d
            if (rem <= 0) return

            // 9. Top-right straight back to top center
            d = Math.min(rem, topHalf)
            ctx.lineTo(x + w - r - d, y)
        }

        onPaint: {
            var ctx = getContext("2d")
            ctx.reset()
            if (width <= 0 || height <= 0) {
                return
            }

            var lineWidth = Math.max(4, Math.min(5.5, height * 0.10))
            var pad = lineWidth * 0.5 + 3
            var rx = pad
            var ry = pad
            var rw = width - pad * 2
            var rh = height - pad * 2
            if (rw <= 0 || rh <= 0) {
                return
            }
            var cornerR = Math.min(12, Math.min(rw, rh) * 0.28)

            // Background rounded-rectangle track
            traceRoundedRect(ctx, rx, ry, rw, rh, cornerR)
            ctx.lineWidth = lineWidth
            ctx.strokeStyle = Qt.rgba(0.18, 0.25, 0.34, 0.85)
            ctx.stroke()

            // Soft outer glow when alive and has data
            if (root.hasData && !root.destroyed) {
                ctx.save()
                ctx.globalAlpha = root.pulseOpacity * 0.22
                traceRoundedRect(ctx, rx, ry, rw, rh, cornerR)
                ctx.lineWidth = lineWidth + 4
                ctx.strokeStyle = root.effectiveColor
                ctx.stroke()
                ctx.restore()
            }

            // Progress border
            var clamped = Math.max(0.0, Math.min(1.0, root.ratio))
            if (root.hasData && clamped > 0.0) {
                ctx.save()
                ctx.globalAlpha = root.pulseOpacity
                if (clamped >= 0.9999) {
                    traceRoundedRect(ctx, rx, ry, rw, rh, cornerR)
                } else {
                    traceRoundedRectProgress(ctx, rx, ry, rw, rh, cornerR, clamped)
                }
                ctx.lineWidth = lineWidth
                ctx.lineCap = "round"
                ctx.lineJoin = "round"
                ctx.strokeStyle = root.effectiveColor
                ctx.stroke()
                ctx.restore()
            }
        }

        Label {
            anchors.centerIn: parent
            text: root.healthText
            color: root.destroyed ? Theme.muted : Theme.text
            font.pixelSize: Math.max(13, Math.min(19, Math.round(canvas.height * 0.38)))
            font.bold: true
            horizontalAlignment: Text.AlignHCenter
        }
    }

    Label {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        text: root.label
        color: Theme.muted
        font.pixelSize: Theme.smallSize
        elide: Text.ElideRight
    }
}
