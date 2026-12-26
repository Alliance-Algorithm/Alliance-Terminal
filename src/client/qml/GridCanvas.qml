import QtQuick
import QtQuick.Controls
import "."

Item {
    id: root
    objectName: "gridCanvas"

    readonly property var metrics: layoutController.computeGridMetrics(width, height)
    readonly property real pad: metrics.pad !== undefined ? metrics.pad : Theme.space2
    readonly property real gap: metrics.gap !== undefined ? metrics.gap : Theme.space2
    readonly property real cellW: metrics.cellW !== undefined ? metrics.cellW : 40
    readonly property real cellH: metrics.cellH !== undefined ? metrics.cellH : 40
    readonly property real stepX: metrics.stepX !== undefined ? metrics.stepX : 48
    readonly property real stepY: metrics.stepY !== undefined ? metrics.stepY : 48

    function rectLeft(col) { return pad + col * stepX }
    function rectTop(row) { return pad + row * stepY }
    function rectWidth(colSpan) { return colSpan * cellW + (colSpan - 1) * gap }
    function rectHeight(rowSpan) { return rowSpan * cellH + (rowSpan - 1) * gap }

    Rectangle {
        anchors.fill: parent
        color: Theme.background
    }

    // Subtle 24x14 architectural grid backdrop shown in edit mode
    Canvas {
        id: gridBg
        anchors.fill: parent
        visible: layoutController.editing
        opacity: visible ? 0.72 : 0.0
        onWidthChanged: if (visible) requestPaint()
        onHeightChanged: if (visible) requestPaint()
        onVisibleChanged: if (visible) requestPaint()

        onPaint: {
            var ctx = getContext("2d")
            ctx.reset()
            ctx.strokeStyle = "#1b212e"
            ctx.lineWidth = 1
            if (ctx.setLineDash) {
                ctx.setLineDash([3, 3])
            }
            var cols = layoutController.gridCols
            var rows = layoutController.gridRows
            for (var r = 0; r < rows; ++r) {
                var y = root.rectTop(r)
                for (var c = 0; c < cols; ++c) {
                    var x = root.rectLeft(c)
                    ctx.strokeRect(Math.round(x) + 0.5, Math.round(y) + 0.5,
                                   Math.max(1, Math.round(root.cellW) - 1),
                                   Math.max(1, Math.round(root.cellH) - 1))
                }
            }
        }
    }

    // Live drop target ghost box
    Rectangle {
        id: ghostBox
        z: 30
        visible: layoutController.editing && layoutController.gridDraggingId.length > 0
        readonly property var gr: layoutController.gridGhostRect || ({})
        readonly property bool valid: layoutController.gridGhostValid

        x: root.rectLeft(gr.col !== undefined ? gr.col : 0)
        y: root.rectTop(gr.row !== undefined ? gr.row : 0)
        width: root.rectWidth(gr.colSpan !== undefined ? gr.colSpan : 1)
        height: root.rectHeight(gr.rowSpan !== undefined ? gr.rowSpan : 1)
        radius: Theme.radius
        color: valid
               ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.14)
               : Qt.rgba(Theme.bad.r, Theme.bad.g, Theme.bad.b, 0.18)
        border.color: valid ? Theme.accent : Theme.bad
        border.width: 1.5

        Behavior on x { NumberAnimation { duration: 60; easing.type: Easing.Linear } }
        Behavior on y { NumberAnimation { duration: 60; easing.type: Easing.Linear } }
        Behavior on width { NumberAnimation { duration: 60; easing.type: Easing.Linear } }
        Behavior on height { NumberAnimation { duration: 60; easing.type: Easing.Linear } }
    }

    // Cards layer backed by stable GridLayoutModel
    Repeater {
        model: layoutController.gridModel

        delegate: Item {
            id: slotDelegate
            required property string cardId
            required property string title
            required property string description
            required property string source
            required property string qmlUrl
            required property bool implementedInM3
            required property int col
            required property int row
            required property int colSpan
            required property int rowSpan
            required property bool displaced

            property string activeDragKind: ""
            property real dragStartX: 0
            property real dragStartY: 0
            property real dragStartW: 0
            property real dragStartH: 0
            property real dragDx: 0
            property real dragDy: 0

            readonly property bool isBeingDragged: activeDragKind.length > 0
            readonly property real slotX: root.rectLeft(col)
            readonly property real slotY: root.rectTop(row)
            readonly property real slotW: root.rectWidth(colSpan)
            readonly property real slotH: root.rectHeight(rowSpan)

            objectName: "gridSlot_" + cardId
            z: isBeingDragged ? 40 : 10
            opacity: isBeingDragged ? 0.92 : 1.0
            x: activeDragKind === "move" ? (dragStartX + dragDx) : slotX
            y: activeDragKind === "move" ? (dragStartY + dragDy) : slotY
            width: activeDragKind === "resize" ? Math.max(80, dragStartW + dragDx) : slotW
            height: activeDragKind === "resize" ? Math.max(54, dragStartH + dragDy) : slotH

            Behavior on x {
                enabled: !slotDelegate.isBeingDragged && layoutController.editing
                NumberAnimation { duration: 120; easing.type: Easing.OutCubic }
            }
            Behavior on y {
                enabled: !slotDelegate.isBeingDragged && layoutController.editing
                NumberAnimation { duration: 120; easing.type: Easing.OutCubic }
            }
            Behavior on width {
                enabled: !slotDelegate.isBeingDragged && layoutController.editing
                NumberAnimation { duration: 120; easing.type: Easing.OutCubic }
            }
            Behavior on height {
                enabled: !slotDelegate.isBeingDragged && layoutController.editing
                NumberAnimation { duration: 120; easing.type: Easing.OutCubic }
            }

            CardHost {
                anchors.fill: parent
                cardId: slotDelegate.cardId
                cardTitle: slotDelegate.title
                cardDescription: slotDelegate.description
                cardSource: slotDelegate.source
                cardQmlUrl: slotDelegate.qmlUrl
                cardImplemented: slotDelegate.implementedInM3
                isHud: false
                cardOpacity: 1.0
                editing: layoutController.editing
                displaced: slotDelegate.displaced
                dragging: slotDelegate.isBeingDragged
                dragCoordinateSpace: root
                coordText: slotDelegate.col + "," + slotDelegate.row + "  "
                           + slotDelegate.colSpan + "×" + slotDelegate.rowSpan

                onMoveStarted: {
                    slotDelegate.dragStartX = slotDelegate.slotX
                    slotDelegate.dragStartY = slotDelegate.slotY
                    slotDelegate.dragStartW = slotDelegate.slotW
                    slotDelegate.dragStartH = slotDelegate.slotH
                    slotDelegate.dragDx = 0
                    slotDelegate.dragDy = 0
                    slotDelegate.activeDragKind = "move"
                    layoutController.beginGridDrag(slotDelegate.cardId, "move")
                }

                onMoveUpdated: function(dx, dy, curX, curY) {
                    slotDelegate.dragDx = dx
                    slotDelegate.dragDy = dy
                    layoutController.updateGridDrag(dx, dy, curX, curY, root.width, root.height)
                }

                onMoveFinished: {
                    slotDelegate.activeDragKind = ""
                    slotDelegate.dragDx = 0
                    slotDelegate.dragDy = 0
                    layoutController.finishGridDrag()
                }

                onResizeStarted: {
                    slotDelegate.dragStartX = slotDelegate.slotX
                    slotDelegate.dragStartY = slotDelegate.slotY
                    slotDelegate.dragStartW = slotDelegate.slotW
                    slotDelegate.dragStartH = slotDelegate.slotH
                    slotDelegate.dragDx = 0
                    slotDelegate.dragDy = 0
                    slotDelegate.activeDragKind = "resize"
                    layoutController.beginGridDrag(slotDelegate.cardId, "resize")
                }

                onResizeUpdated: function(dx, dy, curX, curY) {
                    slotDelegate.dragDx = dx
                    slotDelegate.dragDy = dy
                    layoutController.updateGridDrag(dx, dy, curX, curY, root.width, root.height)
                }

                onResizeFinished: {
                    slotDelegate.activeDragKind = ""
                    slotDelegate.dragDx = 0
                    slotDelegate.dragDy = 0
                    layoutController.finishGridDrag()
                }

                onRemoveRequested: layoutController.removeCard(slotDelegate.cardId)
            }
        }
    }
}
