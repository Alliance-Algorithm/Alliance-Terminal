import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "."

// Unified card host shared by built-in and Mod cards:
// - clips child rendering strictly inside slot bounds;
// - isolates Loader errors without impacting other cards;
// - blocks all inner pointer/wheel events while in layout edit mode.
Rectangle {
    id: host

    property string cardId: ""
    property string cardTitle: ""
    property string cardDescription: ""
    property string cardSource: "builtin"
    property string cardQmlUrl: ""
    property bool cardImplemented: false
    property bool isHud: false
    property real cardOpacity: 1.0
    property bool editing: false
    property bool selected: false
    property bool displaced: false
    property bool dragging: false
    property string coordText: ""
    property Item dragCoordinateSpace: null

    signal cardClicked()
    signal moveStarted(real startX, real startY)
    signal moveUpdated(real dx, real dy, real curX, real curY)
    signal moveFinished()
    signal resizeStarted(real startX, real startY)
    signal resizeUpdated(real dx, real dy, real curX, real curY)
    signal resizeFinished()
    signal removeRequested()

    clip: true
    radius: Theme.radius
    color: host.isHud
           ? Qt.rgba(0.06, 0.08, 0.11, host.cardOpacity)
           : Theme.panel
    border.color: {
        if (host.dragging) {
            return Theme.accent
        }
        if (host.displaced) {
            return Theme.warn
        }
        if (host.editing && host.selected) {
            return Theme.accent
        }
        return host.isHud ? Qt.rgba(1, 1, 1, 0.09) : Theme.panelBorder
    }
    border.width: (host.dragging || host.displaced || (host.editing && host.selected)) ? 1.5 : 1

    // Isolated card content loader
    Loader {
        id: cardLoader
        anchors.fill: parent
        anchors.margins: 1
        source: host.cardQmlUrl
        opacity: host.isHud ? Math.max(0.45, host.cardOpacity) : 1.0

        onLoaded: {
            if (!item) {
                return
            }
            if (item.hasOwnProperty("cardId")) item.cardId = Qt.binding(function() { return host.cardId })
            if (item.hasOwnProperty("cardTitle")) item.cardTitle = Qt.binding(function() { return host.cardTitle })
            if (item.hasOwnProperty("cardDescription")) item.cardDescription = Qt.binding(function() { return host.cardDescription })
            if (item.hasOwnProperty("isHud")) item.isHud = Qt.binding(function() { return host.isHud })
            if (item.hasOwnProperty("editing")) item.editing = Qt.binding(function() { return host.editing })
        }
    }

    // Error isolation fallback (prevents a broken card from affecting the workspace)
    Rectangle {
        visible: cardLoader.status === Loader.Error
        anchors.fill: parent
        anchors.margins: Theme.space1
        radius: Theme.radius - 2
        color: Theme.panelAlt

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: Theme.space3
            spacing: Theme.space2

            RowLayout {
                spacing: Theme.space2
                LineIcon {
                    name: "alert"
                    width: 14
                    height: 14
                    color: Theme.bad
                }
                Label {
                    Layout.fillWidth: true
                    text: "卡片加载异常 · " + host.cardTitle
                    color: Theme.text
                    font.pixelSize: Theme.smallSize
                    font.bold: true
                    elide: Text.ElideRight
                }
            }

            Label {
                Layout.fillWidth: true
                text: host.cardQmlUrl
                color: Theme.muted
                font.pixelSize: Theme.microSize
                font.family: Theme.fontMono
                elide: Text.ElideMiddle
            }

            Label {
                Layout.fillWidth: true
                Layout.fillHeight: true
                text: "已局部隔离，其余卡片与通信链路正常运行。"
                color: Theme.subtle
                font.pixelSize: Theme.smallSize
                wrapMode: Text.WordWrap
            }
        }
    }

    // Anti-misclick edit overlay: absorbs all pointer & wheel input during layout editing
    Rectangle {
        id: editOverlay
        objectName: "editOverlay_" + host.cardId
        visible: host.editing
        anchors.fill: parent
        z: 20
        radius: Theme.radius
        color: host.selected || host.dragging
               ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.14)
               : Qt.rgba(0.04, 0.05, 0.07, 0.52)
        border.color: {
            if (host.dragging) return Theme.accent
            if (host.displaced) return Theme.warn
            if (host.selected) return Theme.accent
            return moveArea.containsMouse ? Theme.borderStrong : Qt.rgba(1, 1, 1, 0.12)
        }
        border.width: (host.dragging || host.displaced || host.selected) ? 1.5 : 1

        WheelHandler {
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: function(event) {
                event.accepted = true
            }
        }

        // Full-card move drag surface (below removeBtn & resizeHandle)
        MouseArea {
            id: moveArea
            objectName: "moveArea_" + host.cardId
            anchors.fill: parent
            z: 22
            acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
            hoverEnabled: true
            preventStealing: true
            cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor

            property real pressSceneX: 0
            property real pressSceneY: 0
            property bool activeLeft: false

            onPressed: function(mouse) {
                mouse.accepted = true
                host.cardClicked()
                if (mouse.button !== Qt.LeftButton) {
                    return
                }
                var ref = host.dragCoordinateSpace || host.parent
                var pt = moveArea.mapToItem(ref, mouse.x, mouse.y)
                pressSceneX = pt.x
                pressSceneY = pt.y
                activeLeft = true
                host.moveStarted(pt.x, pt.y)
            }

            onPositionChanged: function(mouse) {
                if (!activeLeft) {
                    return
                }
                var ref = host.dragCoordinateSpace || host.parent
                var pt = moveArea.mapToItem(ref, mouse.x, mouse.y)
                host.moveUpdated(pt.x - pressSceneX, pt.y - pressSceneY, pt.x, pt.y)
            }

            onReleased: function(mouse) {
                if (!activeLeft) {
                    return
                }
                activeLeft = false
                host.moveFinished()
            }

            onCanceled: {
                if (activeLeft) {
                    activeLeft = false
                    host.moveFinished()
                }
            }
        }

        // Top-right remove button (always anchored cleanly, never clipped on small cards)
        Rectangle {
            id: removeBtn
            objectName: "removeBtn_" + host.cardId
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.topMargin: Theme.space1
            anchors.rightMargin: Theme.space1
            width: 24
            height: 24
            z: 32
            radius: Theme.radiusSm
            color: rmMouse.containsMouse ? Theme.bad : Qt.rgba(0.05, 0.06, 0.09, 0.86)

            LineIcon {
                anchors.centerIn: parent
                name: "close"
                width: 12
                height: 12
                strokeWidth: 1.7
                color: rmMouse.containsMouse ? "#ffffff" : Theme.textSecondary
            }

            MouseArea {
                id: rmMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                preventStealing: true
                onPressed: function(mouse) { mouse.accepted = true }
                onClicked: host.removeRequested()
            }
        }

        // Top-left title badge (borderless translucent chip, elides only when card is narrow)
        Rectangle {
            id: titleBadge
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.topMargin: Theme.space1
            anchors.leftMargin: Theme.space1
            readonly property real naturalWidth:
                titleLbl.implicitWidth
                + (host.cardSource === "mod" ? (modTagLbl.implicitWidth + Theme.space1) : 0)
                + Theme.space4
            width: Math.min(naturalWidth,
                            Math.max(40, editOverlay.width - removeBtn.width - Theme.space3))
            height: 24
            z: 26
            clip: true
            radius: Theme.radiusSm
            color: Qt.rgba(0.05, 0.06, 0.09, 0.84)

            RowLayout {
                id: titleRow
                anchors.fill: parent
                anchors.leftMargin: Theme.space2
                anchors.rightMargin: Theme.space2
                spacing: Theme.space1

                Label {
                    id: modTagLbl
                    visible: host.cardSource === "mod"
                    text: "MOD"
                    color: Theme.accent
                    font.pixelSize: Theme.microSize
                    font.family: Theme.fontMono
                    font.bold: true
                }

                Label {
                    id: titleLbl
                    Layout.fillWidth: true
                    text: host.cardTitle
                    color: Theme.text
                    font.pixelSize: Theme.smallSize
                    font.weight: Font.Medium
                    elide: Text.ElideRight
                }
            }
        }

        // Bottom-left geometry readout chip
        Rectangle {
            visible: host.coordText.length > 0 && host.height >= 56 && host.width >= 96
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            anchors.leftMargin: Theme.space1
            anchors.bottomMargin: Theme.space1
            width: Math.min(coordLbl.implicitWidth + Theme.space2 + 4,
                            Math.max(32, editOverlay.width - resizeHandle.width - Theme.space3))
            height: 20
            z: 26
            clip: true
            radius: Theme.radiusSm
            color: Qt.rgba(0.05, 0.06, 0.09, 0.82)

            Label {
                id: coordLbl
                anchors.verticalCenter: parent.verticalCenter
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: 6
                anchors.rightMargin: 6
                text: host.coordText
                color: Theme.muted
                font.pixelSize: Theme.microSize
                font.family: Theme.fontMono
                elide: Text.ElideRight
            }
        }

        // Bottom-right resize handle (generous 28x28 hit area, minimal diagonal grip icon)
        Item {
            id: resizeHandle
            objectName: "resizeHandle_" + host.cardId
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            width: 28
            height: 28
            z: 32

            LineIcon {
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.rightMargin: Theme.space1
                anchors.bottomMargin: Theme.space1
                width: 14
                height: 14
                name: "resize"
                strokeWidth: 1.6
                color: (resizeMouse.containsMouse || resizeMouse.pressed) ? Theme.text : Theme.accent
            }

            MouseArea {
                id: resizeMouse
                anchors.fill: parent
                hoverEnabled: true
                preventStealing: true
                cursorShape: Qt.SizeFDiagCursor

                property real pressSceneX: 0
                property real pressSceneY: 0
                property bool activeResize: false

                onPressed: function(mouse) {
                    mouse.accepted = true
                    host.cardClicked()
                    if (mouse.button !== Qt.LeftButton) {
                        return
                    }
                    var ref = host.dragCoordinateSpace || host.parent
                    var pt = resizeMouse.mapToItem(ref, mouse.x, mouse.y)
                    pressSceneX = pt.x
                    pressSceneY = pt.y
                    activeResize = true
                    host.resizeStarted(pt.x, pt.y)
                }

                onPositionChanged: function(mouse) {
                    if (!activeResize) {
                        return
                    }
                    var ref = host.dragCoordinateSpace || host.parent
                    var pt = resizeMouse.mapToItem(ref, mouse.x, mouse.y)
                    host.resizeUpdated(pt.x - pressSceneX, pt.y - pressSceneY, pt.x, pt.y)
                }

                onReleased: function(mouse) {
                    if (!activeResize) {
                        return
                    }
                    activeResize = false
                    host.resizeFinished()
                }

                onCanceled: {
                    if (activeResize) {
                        activeResize = false
                        host.resizeFinished()
                    }
                }
            }
        }
    }
}
