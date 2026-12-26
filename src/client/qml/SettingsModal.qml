import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "."

// In-window modal settings center (focus-stable across X11, Wayland, and fullscreen).
Item {
    id: root
    anchors.fill: parent
    visible: app.settingsOpen
    z: 100

    property string draftBroker: ""
    property string draftClientId: ""
    property string draftVideoPort: "3334"
    property string draftIpcSocket: ""

    function syncDraftFromNode() {
        var cfg = app.nodeConfig || ({})
        draftBroker = cfg.mqttBroker || "tcp://192.168.12.1:3333"
        draftClientId = cfg.clientId || app.clientId || "1"
        draftVideoPort = cfg.videoUdpPort ? String(cfg.videoUdpPort) : "3334"
        draftIpcSocket = cfg.ipcSocketPath || ""
    }

    onVisibleChanged: {
        if (visible) {
            syncDraftFromNode()
        }
    }

    Connections {
        target: app
        function onSnapshotChanged() {
            if (root.visible && !app.configPending && root.draftIpcSocket.length === 0) {
                root.syncDraftFromNode()
            }
        }
    }

    // Scrim backdrop
    Rectangle {
        anchors.fill: parent
        color: Qt.rgba(0, 0, 0, 0.62)

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.AllButtons
            onClicked: app.closeSettings()
        }
    }

    // Modal frame (single outer hairline; inner sections separated strictly by tone & spacing)
    Rectangle {
        id: dialogCard
        width: Math.min(760, parent.width - Theme.space6 * 2)
        height: Math.min(584, parent.height - Theme.space6 * 2)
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

            // Header bar (48px)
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
                        text: "设置"
                        color: Theme.text
                        font.pixelSize: Theme.titleSize
                        font.weight: Font.DemiBold
                    }

                    Item { Layout.fillWidth: true }

                    Rectangle {
                        Layout.preferredWidth: Theme.controlHeight
                        Layout.preferredHeight: Theme.controlHeight
                        radius: Theme.radiusSm
                        color: closeMouse.containsMouse ? Theme.panelHover : "transparent"

                        LineIcon {
                            anchors.centerIn: parent
                            name: "close"
                            width: 13
                            height: 13
                            color: closeMouse.containsMouse ? Theme.text : Theme.muted
                        }

                        MouseArea {
                            id: closeMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: app.closeSettings()
                        }
                    }
                }
            }

            // Body: left nav + right scrolled pages
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                // Left sidebar navigation
                Rectangle {
                    Layout.preferredWidth: 164
                    Layout.fillHeight: true
                    color: Theme.surface

                    Rectangle {
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.right: parent.right
                        width: 1
                        color: Theme.divider
                    }

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: Theme.space2
                        spacing: Theme.space1

                        Repeater {
                            model: [
                                { key: "layout", title: "画板与布局", icon: "grid" },
                                { key: "connection", title: "身份与连接", icon: "link" },
                                { key: "mods", title: "Mod 卡片", icon: "layers" }
                            ]
                            delegate: Rectangle {
                                required property var modelData
                                readonly property bool active: app.settingsTab === modelData.key
                                Layout.fillWidth: true
                                Layout.preferredHeight: 34
                                radius: Theme.radiusSm
                                color: active
                                       ? Theme.panelAlt
                                       : (tabMouse.containsMouse ? Theme.panel : "transparent")

                                // Subtle 2px active left bar
                                Rectangle {
                                    visible: active
                                    anchors.left: parent.left
                                    anchors.top: parent.top
                                    anchors.bottom: parent.bottom
                                    anchors.topMargin: 7
                                    anchors.bottomMargin: 7
                                    width: 2
                                    radius: 1
                                    color: Theme.accent
                                }

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.space3
                                    anchors.rightMargin: Theme.space2
                                    spacing: Theme.space2

                                    LineIcon {
                                        name: modelData.icon
                                        width: 14
                                        height: 14
                                        color: active ? Theme.text : Theme.muted
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        text: modelData.title
                                        color: active ? Theme.text : Theme.muted
                                        font.pixelSize: Theme.bodySize
                                        font.weight: active ? Font.Medium : Font.Normal
                                    }
                                }

                                MouseArea {
                                    id: tabMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: app.settingsTab = modelData.key
                                }
                            }
                        }

                        Item { Layout.fillHeight: true }

                        Label {
                            Layout.leftMargin: Theme.space2
                            Layout.bottomMargin: Theme.space1
                            text: "v" + app.appVersion
                            color: Theme.subtle
                            font.pixelSize: Theme.microSize
                            font.family: Theme.fontMono
                        }
                    }
                }

                // Right content area
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    // =========================================================
                    // Tab 1: 画板与布局
                    // =========================================================
                    ScrollView {
                        id: layoutScroll
                        anchors.fill: parent
                        visible: app.settingsTab === "layout"
                        clip: true
                        contentWidth: availableWidth

                        ColumnLayout {
                            width: layoutScroll.availableWidth
                            spacing: Theme.space3

                            Item { Layout.preferredHeight: Theme.space2 }

                            // Section 1: Layout edit trigger
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.leftMargin: Theme.space5
                                Layout.rightMargin: Theme.space5
                                implicitHeight: editRow.implicitHeight + Theme.space4 * 2
                                radius: Theme.radius
                                color: Theme.panelAlt

                                RowLayout {
                                    id: editRow
                                    anchors.fill: parent
                                    anchors.margins: Theme.space4
                                    spacing: Theme.space4

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: Theme.space1
                                        Label {
                                            text: "画板布局编辑"
                                            color: Theme.text
                                            font.pixelSize: Theme.bodySize
                                            font.weight: Font.DemiBold
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            text: "常态下卡片锁定防误触；开启编辑后可拖拽、缩放与增删卡片。"
                                            color: Theme.muted
                                            font.pixelSize: Theme.smallSize
                                            wrapMode: Text.WordWrap
                                        }
                                    }

                                    Rectangle {
                                        implicitWidth: enterEditRow.implicitWidth + Theme.space4 + 4
                                        implicitHeight: Theme.controlHeightLg
                                        radius: Theme.radiusSm
                                        color: enterEditMouse.containsMouse ? Theme.accentHover : Theme.accent

                                        RowLayout {
                                            id: enterEditRow
                                            anchors.centerIn: parent
                                            spacing: Theme.space1 + 2

                                            LineIcon {
                                                name: "edit"
                                                width: 13
                                                height: 13
                                                color: "#07111c"
                                            }

                                            Label {
                                                text: layoutController.editing ? "返回画板" : "进入编辑"
                                                color: "#07111c"
                                                font.pixelSize: Theme.smallSize
                                                font.weight: Font.DemiBold
                                            }
                                        }

                                        MouseArea {
                                            id: enterEditMouse
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: {
                                                app.closeSettings()
                                                layoutController.enterEditMode()
                                            }
                                        }
                                    }
                                }
                            }

                            // Section 2: Canvas mode
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.leftMargin: Theme.space5
                                Layout.rightMargin: Theme.space5
                                implicitHeight: canvasCol.implicitHeight + Theme.space4 * 2
                                radius: Theme.radius
                                color: Theme.panelAlt

                                ColumnLayout {
                                    id: canvasCol
                                    anchors.fill: parent
                                    anchors.margins: Theme.space4
                                    spacing: Theme.space3

                                    Label {
                                        text: "画板模式"
                                        color: Theme.text
                                        font.pixelSize: Theme.bodySize
                                        font.weight: Font.DemiBold
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: Theme.space2

                                        Repeater {
                                            model: [
                                                {
                                                    key: "grid",
                                                    icon: "grid",
                                                    title: "网格画板",
                                                    spec: "24×14",
                                                    desc: "多面板分栏拼装，支持挤开、互换与缩放"
                                                },
                                                {
                                                    key: "hud",
                                                    icon: "hud",
                                                    title: "图传叠加",
                                                    spec: "16:9 HUD",
                                                    desc: "16:9 图传底层满屏，半透明卡片自由叠放"
                                                }
                                            ]
                                            delegate: Rectangle {
                                                required property var modelData
                                                readonly property bool selected: layoutController.canvasMode === modelData.key
                                                Layout.fillWidth: true
                                                Layout.preferredWidth: 1
                                                implicitHeight: cmCol.implicitHeight + Theme.space3 * 2
                                                radius: Theme.radiusSm + 2
                                                color: selected
                                                       ? Theme.accentMuted
                                                       : (cmMouse.containsMouse ? Theme.panelHover : Theme.surface)
                                                border.color: selected ? Theme.accent : "transparent"
                                                border.width: selected ? 1 : 0

                                                ColumnLayout {
                                                    id: cmCol
                                                    anchors.fill: parent
                                                    anchors.margins: Theme.space3
                                                    spacing: Theme.space1 + 2

                                                    RowLayout {
                                                        Layout.fillWidth: true
                                                        spacing: Theme.space2

                                                        LineIcon {
                                                            name: modelData.icon
                                                            width: 14
                                                            height: 14
                                                            color: selected ? Theme.accent : Theme.muted
                                                        }

                                                        Label {
                                                            text: modelData.title
                                                            color: Theme.text
                                                            font.pixelSize: Theme.bodySize
                                                            font.weight: selected ? Font.DemiBold : Font.Medium
                                                        }

                                                        Item { Layout.fillWidth: true }

                                                        Label {
                                                            text: modelData.spec
                                                            color: selected ? Theme.accent : Theme.subtle
                                                            font.pixelSize: Theme.microSize
                                                            font.family: Theme.fontMono
                                                        }
                                                    }

                                                    Label {
                                                        Layout.fillWidth: true
                                                        text: modelData.desc
                                                        color: Theme.muted
                                                        font.pixelSize: Theme.smallSize
                                                        wrapMode: Text.WordWrap
                                                    }
                                                }

                                                MouseArea {
                                                    id: cmMouse
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: layoutController.canvasMode = modelData.key
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            // Section 3: Display & video rotation
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.leftMargin: Theme.space5
                                Layout.rightMargin: Theme.space5
                                implicitHeight: winCol.implicitHeight + Theme.space4 * 2
                                radius: Theme.radius
                                color: Theme.panelAlt

                                ColumnLayout {
                                    id: winCol
                                    anchors.fill: parent
                                    anchors.margins: Theme.space4
                                    spacing: Theme.space3

                                    Label {
                                        text: "显示与画面"
                                        color: Theme.text
                                        font.pixelSize: Theme.bodySize
                                        font.weight: Font.DemiBold
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: Theme.space2

                                        Repeater {
                                            model: [
                                                {
                                                    key: "windowed",
                                                    icon: "window",
                                                    title: "自由窗口",
                                                    spec: "",
                                                    desc: "保留标题栏，支持任意拖拽缩放"
                                                },
                                                {
                                                    key: "borderless_fullscreen",
                                                    icon: "fullscreen",
                                                    title: "全屏显示",
                                                    spec: "F11",
                                                    desc: "占满当前屏幕，按 F11 或 Esc 恢复"
                                                }
                                            ]
                                            delegate: Rectangle {
                                                required property var modelData
                                                readonly property bool selected: layoutController.windowMode === modelData.key
                                                Layout.fillWidth: true
                                                Layout.preferredWidth: 1
                                                implicitHeight: wmCol.implicitHeight + Theme.space3 * 2
                                                radius: Theme.radiusSm + 2
                                                color: selected
                                                       ? Theme.accentMuted
                                                       : (wmMouse.containsMouse ? Theme.panelHover : Theme.surface)
                                                border.color: selected ? Theme.accent : "transparent"
                                                border.width: selected ? 1 : 0

                                                ColumnLayout {
                                                    id: wmCol
                                                    anchors.fill: parent
                                                    anchors.margins: Theme.space3
                                                    spacing: Theme.space1 + 2

                                                    RowLayout {
                                                        Layout.fillWidth: true
                                                        spacing: Theme.space2

                                                        LineIcon {
                                                            name: modelData.icon
                                                            width: 14
                                                            height: 14
                                                            color: selected ? Theme.accent : Theme.muted
                                                        }

                                                        Label {
                                                            text: modelData.title
                                                            color: Theme.text
                                                            font.pixelSize: Theme.bodySize
                                                            font.weight: selected ? Font.DemiBold : Font.Medium
                                                        }

                                                        Item { Layout.fillWidth: true }

                                                        Label {
                                                            visible: modelData.spec.length > 0
                                                            text: modelData.spec
                                                            color: selected ? Theme.accent : Theme.subtle
                                                            font.pixelSize: Theme.microSize
                                                            font.family: Theme.fontMono
                                                        }
                                                    }

                                                    Label {
                                                        Layout.fillWidth: true
                                                        text: modelData.desc
                                                        color: Theme.muted
                                                        font.pixelSize: Theme.smallSize
                                                        wrapMode: Text.WordWrap
                                                    }
                                                }

                                                MouseArea {
                                                    id: wmMouse
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: layoutController.windowMode = modelData.key
                                                }
                                            }
                                        }
                                    }

                                    // Hairline separator inside display section
                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 1
                                        color: Theme.divider
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: Theme.space3

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 2
                                            Label {
                                                Layout.fillWidth: true
                                                text: "图传画面旋转"
                                                color: Theme.textSecondary
                                                font.pixelSize: Theme.smallSize
                                                font.weight: Font.Medium
                                            }
                                            Label {
                                                Layout.fillWidth: true
                                                text: "适配倒装图传相机，渲染端零开销 180° 翻转"
                                                color: Theme.muted
                                                font.pixelSize: Theme.microSize
                                            }
                                        }

                                        Item { Layout.fillWidth: true }

                                        Rectangle {
                                            implicitWidth: rotBtnRow.implicitWidth + Theme.space3 + 4
                                            implicitHeight: Theme.controlHeight
                                            radius: Theme.radiusSm
                                            color: rotMouse.containsMouse ? Theme.panelHover : Theme.surface

                                            RowLayout {
                                                id: rotBtnRow
                                                anchors.centerIn: parent
                                                spacing: Theme.space1 + 2

                                                LineIcon {
                                                    name: "rotate"
                                                    width: 13
                                                    height: 13
                                                    color: Theme.textSecondary
                                                }

                                                Label {
                                                    text: layoutController.videoRotationDeg + "°"
                                                    color: Theme.text
                                                    font.pixelSize: Theme.smallSize
                                                    font.family: Theme.fontMono
                                                    font.weight: Font.Medium
                                                }
                                            }

                                            MouseArea {
                                                id: rotMouse
                                                anchors.fill: parent
                                                hoverEnabled: true
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: layoutController.toggleVideoRotation()
                                            }
                                        }
                                    }
                                }
                            }

                            // Section 4: Reset active canvas
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.leftMargin: Theme.space5
                                Layout.rightMargin: Theme.space5
                                implicitHeight: resetRow.implicitHeight + Theme.space4 * 2
                                radius: Theme.radius
                                color: Theme.panelAlt

                                RowLayout {
                                    id: resetRow
                                    anchors.fill: parent
                                    anchors.margins: Theme.space4
                                    spacing: Theme.space4

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: Theme.space1
                                        Label {
                                            text: layoutController.canvasMode === "hud"
                                                  ? "重置图传叠加画板"
                                                  : "重置网格画板"
                                            color: Theme.text
                                            font.pixelSize: Theme.bodySize
                                            font.weight: Font.DemiBold
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            text: "仅恢复当前激活画板的初始排版，不影响另一画板配置。"
                                            color: Theme.muted
                                            font.pixelSize: Theme.smallSize
                                            wrapMode: Text.WordWrap
                                        }
                                    }

                                    Rectangle {
                                        implicitWidth: rstBtnRow.implicitWidth + Theme.space3 + 4
                                        implicitHeight: Theme.controlHeightLg
                                        radius: Theme.radiusSm
                                        color: rstBtnMouse.containsMouse ? Theme.panelHover : Theme.surface

                                        RowLayout {
                                            id: rstBtnRow
                                            anchors.centerIn: parent
                                            spacing: Theme.space1 + 2

                                            LineIcon {
                                                name: "reset"
                                                width: 13
                                                height: 13
                                                color: Theme.textSecondary
                                            }

                                            Label {
                                                text: "恢复默认"
                                                color: Theme.text
                                                font.pixelSize: Theme.smallSize
                                            }
                                        }

                                        MouseArea {
                                            id: rstBtnMouse
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: layoutController.restoreDefaultActiveCanvas()
                                        }
                                    }
                                }
                            }

                            Item { Layout.preferredHeight: Theme.space3 }
                        }
                    }

                    // =========================================================
                    // Tab 2: 身份与连接
                    // =========================================================
                    ScrollView {
                        id: connScroll
                        anchors.fill: parent
                        visible: app.settingsTab === "connection"
                        clip: true
                        contentWidth: availableWidth

                        ColumnLayout {
                            width: connScroll.availableWidth
                            spacing: Theme.space3

                            Item { Layout.preferredHeight: Theme.space2 }

                            // ClientID selector
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.leftMargin: Theme.space5
                                Layout.rightMargin: Theme.space5
                                implicitHeight: cidSection.implicitHeight + Theme.space4 * 2
                                radius: Theme.radius
                                color: Theme.panelAlt

                                ColumnLayout {
                                    id: cidSection
                                    anchors.fill: parent
                                    anchors.margins: Theme.space4
                                    spacing: Theme.space3

                                    RowLayout {
                                        Layout.fillWidth: true
                                        Label {
                                            text: "机器人身份 (ClientID)"
                                            color: Theme.text
                                            font.pixelSize: Theme.bodySize
                                            font.weight: Font.DemiBold
                                        }
                                        Item { Layout.fillWidth: true }
                                        RowLayout {
                                            spacing: Theme.space1 + 2
                                            Rectangle {
                                                Layout.preferredWidth: 6
                                                Layout.preferredHeight: 6
                                                radius: 3
                                                color: Theme.allyColor(app.isRedPerspective)
                                            }
                                            Label {
                                                text: Theme.clientIdLabel(app.clientId)
                                                color: Theme.textSecondary
                                                font.pixelSize: Theme.smallSize
                                                font.family: Theme.fontMono
                                            }
                                        }
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        text: "切换后立即重连 MQTT 并同步红蓝视角，不中断当前内录。"
                                        color: Theme.muted
                                        font.pixelSize: Theme.smallSize
                                        wrapMode: Text.WordWrap
                                    }

                                    GridLayout {
                                        Layout.fillWidth: true
                                        columns: 4
                                        columnSpacing: Theme.space2
                                        rowSpacing: Theme.space2

                                        Repeater {
                                            model: app.validClientIds
                                            delegate: Rectangle {
                                                required property string modelData
                                                readonly property bool isSel: root.draftClientId === modelData
                                                readonly property bool isRed: modelData === "1" || modelData === "3"
                                                                              || modelData === "4" || modelData === "6"
                                                Layout.fillWidth: true
                                                Layout.preferredHeight: Theme.controlHeightLg
                                                radius: Theme.radiusSm
                                                clip: true
                                                color: isSel
                                                       ? Theme.accentMuted
                                                       : (cidArea.containsMouse ? Theme.panelHover : Theme.surface)
                                                border.color: isSel ? Theme.accent : "transparent"
                                                border.width: isSel ? 1 : 0

                                                // Subtle 2px left faction stripe
                                                Rectangle {
                                                    anchors.left: parent.left
                                                    anchors.top: parent.top
                                                    anchors.bottom: parent.bottom
                                                    width: 2
                                                    color: isRed ? Theme.factionRed : Theme.factionBlue
                                                    opacity: isSel ? 1.0 : 0.65
                                                }

                                                Label {
                                                    anchors.centerIn: parent
                                                    text: Theme.clientIdShort(modelData)
                                                    color: isSel ? Theme.text : Theme.textSecondary
                                                    font.pixelSize: Theme.smallSize
                                                    font.family: Theme.fontMono
                                                    font.weight: isSel ? Font.DemiBold : Font.Normal
                                                }

                                                MouseArea {
                                                    id: cidArea
                                                    anchors.fill: parent
                                                    enabled: !app.configPending
                                                    hoverEnabled: true
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: root.draftClientId = modelData
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            // Editable connection params
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.leftMargin: Theme.space5
                                Layout.rightMargin: Theme.space5
                                implicitHeight: connForm.implicitHeight + Theme.space4 * 2
                                radius: Theme.radius
                                color: Theme.panelAlt

                                ColumnLayout {
                                    id: connForm
                                    anchors.fill: parent
                                    anchors.margins: Theme.space4
                                    spacing: Theme.space3

                                    Label {
                                        text: "通信参数"
                                        color: Theme.text
                                        font.pixelSize: Theme.bodySize
                                        font.weight: Font.DemiBold
                                    }

                                    GridLayout {
                                        Layout.fillWidth: true
                                        columns: 2
                                        columnSpacing: Theme.space3
                                        rowSpacing: Theme.space2

                                        Label { text: "MQTT Broker"; color: Theme.muted; font.pixelSize: Theme.smallSize }
                                        TextField {
                                            Layout.fillWidth: true
                                            Layout.preferredHeight: Theme.controlHeightLg
                                            text: root.draftBroker
                                            onTextEdited: root.draftBroker = text
                                            placeholderText: "tcp://192.168.12.1:3333"
                                            placeholderTextColor: Theme.subtle
                                            color: Theme.text
                                            font.pixelSize: Theme.smallSize
                                            font.family: Theme.fontMono
                                            leftPadding: Theme.space2 + 2
                                            rightPadding: Theme.space2 + 2
                                            background: Rectangle {
                                                radius: Theme.radiusSm
                                                color: Theme.surface
                                                border.color: parent.activeFocus ? Theme.accent : "transparent"
                                                border.width: parent.activeFocus ? 1 : 0
                                            }
                                        }

                                        Label { text: "图传 UDP 端口"; color: Theme.muted; font.pixelSize: Theme.smallSize }
                                        TextField {
                                            Layout.fillWidth: true
                                            Layout.preferredHeight: Theme.controlHeightLg
                                            text: root.draftVideoPort
                                            onTextEdited: root.draftVideoPort = text
                                            placeholderText: "3334"
                                            placeholderTextColor: Theme.subtle
                                            inputMethodHints: Qt.ImhDigitsOnly
                                            color: Theme.text
                                            font.pixelSize: Theme.smallSize
                                            font.family: Theme.fontMono
                                            leftPadding: Theme.space2 + 2
                                            rightPadding: Theme.space2 + 2
                                            background: Rectangle {
                                                radius: Theme.radiusSm
                                                color: Theme.surface
                                                border.color: parent.activeFocus ? Theme.accent : "transparent"
                                                border.width: parent.activeFocus ? 1 : 0
                                            }
                                        }

                                        Label { text: "RMCS UDS 路径"; color: Theme.muted; font.pixelSize: Theme.smallSize }
                                        TextField {
                                            Layout.fillWidth: true
                                            Layout.preferredHeight: Theme.controlHeightLg
                                            text: root.draftIpcSocket
                                            onTextEdited: root.draftIpcSocket = text
                                            placeholderText: "~/.local/state/alliance-terminal/run/rmcs/control.sock"
                                            placeholderTextColor: Theme.subtle
                                            color: Theme.text
                                            font.pixelSize: Theme.smallSize
                                            font.family: Theme.fontMono
                                            leftPadding: Theme.space2 + 2
                                            rightPadding: Theme.space2 + 2
                                            background: Rectangle {
                                                radius: Theme.radiusSm
                                                color: Theme.surface
                                                border.color: parent.activeFocus ? Theme.accent : "transparent"
                                                border.width: parent.activeFocus ? 1 : 0
                                            }
                                        }
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: Theme.space3

                                        Label {
                                            Layout.fillWidth: true
                                            text: app.configStatus.length > 0
                                                  ? app.configStatus
                                                  : (app.linkState === "active"
                                                     ? "保存后立即重连生效并写入配置。"
                                                     : "通信节点未连接，暂无法下发配置。")
                                            color: app.configStatusError
                                                   ? Theme.bad
                                                   : (app.configPending ? Theme.warn : Theme.muted)
                                            font.pixelSize: Theme.smallSize
                                            wrapMode: Text.WordWrap
                                        }

                                        Rectangle {
                                            implicitWidth: saveConnLbl.implicitWidth + Theme.space5
                                            implicitHeight: Theme.controlHeightLg
                                            radius: Theme.radiusSm
                                            opacity: (!app.configPending && app.linkState === "active") ? 1.0 : 0.42
                                            color: saveConnMouse.containsMouse ? Theme.accentHover : Theme.accent

                                            Label {
                                                id: saveConnLbl
                                                anchors.centerIn: parent
                                                text: app.configPending ? "应用中…" : "保存并重连"
                                                color: "#07111c"
                                                font.pixelSize: Theme.smallSize
                                                font.weight: Font.DemiBold
                                            }

                                            MouseArea {
                                                id: saveConnMouse
                                                anchors.fill: parent
                                                enabled: !app.configPending && app.linkState === "active"
                                                hoverEnabled: true
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: {
                                                    var portNum = parseInt(root.draftVideoPort, 10)
                                                    if (isNaN(portNum)) {
                                                        portNum = 0
                                                    }
                                                    app.applyNodeConfig(
                                                        root.draftBroker,
                                                        root.draftClientId,
                                                        portNum,
                                                        root.draftIpcSocket)
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            // Runtime diagnostics
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.leftMargin: Theme.space5
                                Layout.rightMargin: Theme.space5
                                implicitHeight: diagCol.implicitHeight + Theme.space4 * 2
                                radius: Theme.radius
                                color: Theme.panelAlt

                                ColumnLayout {
                                    id: diagCol
                                    anchors.fill: parent
                                    anchors.margins: Theme.space4
                                    spacing: Theme.space3

                                    Label {
                                        text: "运行诊断"
                                        color: Theme.text
                                        font.pixelSize: Theme.bodySize
                                        font.weight: Font.DemiBold
                                    }

                                    GridLayout {
                                        Layout.fillWidth: true
                                        columns: 2
                                        columnSpacing: Theme.space4
                                        rowSpacing: Theme.space2

                                        Label { text: "节点模式"; color: Theme.muted; font.pixelSize: Theme.smallSize }
                                        Label { text: app.supervisorLabel; color: Theme.textSecondary; font.pixelSize: Theme.smallSize; Layout.fillWidth: true }

                                        Label { text: "协议版本"; color: Theme.muted; font.pixelSize: Theme.smallSize }
                                        Label { text: app.protocolRev || "--"; color: Theme.textSecondary; font.pixelSize: Theme.smallSize; font.family: Theme.fontMono; Layout.fillWidth: true }

                                        Label { text: "本机 IP"; color: Theme.muted; font.pixelSize: Theme.smallSize }
                                        Label { text: app.localIp; color: Theme.textSecondary; font.pixelSize: Theme.smallSize; font.family: Theme.fontMono; Layout.fillWidth: true }

                                        Label { text: "UI Socket"; color: Theme.muted; font.pixelSize: Theme.smallSize }
                                        Label { text: app.uiSocketPath; color: Theme.textSecondary; font.pixelSize: Theme.smallSize; font.family: Theme.fontMono; elide: Text.ElideMiddle; Layout.fillWidth: true }

                                        Label { text: "图传 Socket"; color: Theme.muted; font.pixelSize: Theme.smallSize }
                                        Label { text: app.videoSocketPath; color: Theme.textSecondary; font.pixelSize: Theme.smallSize; font.family: Theme.fontMono; elide: Text.ElideMiddle; Layout.fillWidth: true }

                                        Label { text: "系统托盘"; color: Theme.muted; font.pixelSize: Theme.smallSize }
                                        Label {
                                            text: app.trayAvailable ? "可用（关闭窗口退至托盘）" : "不可用（关闭窗口时确认退出）"
                                            color: app.trayAvailable ? Theme.good : Theme.warn
                                            font.pixelSize: Theme.smallSize
                                            Layout.fillWidth: true
                                        }
                                    }
                                }
                            }

                            Item { Layout.preferredHeight: Theme.space3 }
                        }
                    }

                    // =========================================================
                    // Tab 3: Mod 卡片
                    // =========================================================
                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: Theme.space5
                        visible: app.settingsTab === "mods"
                        spacing: Theme.space3

                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: modInfoCol.implicitHeight + Theme.space4 * 2
                            radius: Theme.radius
                            color: Theme.panelAlt

                            ColumnLayout {
                                id: modInfoCol
                                anchors.fill: parent
                                anchors.margins: Theme.space4
                                spacing: Theme.space3

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: Theme.space2

                                    LineIcon {
                                        name: "layers"
                                        width: 15
                                        height: 15
                                        color: Theme.textSecondary
                                    }

                                    Label {
                                        text: "外部卡片 Mod"
                                        color: Theme.text
                                        font.pixelSize: Theme.bodySize
                                        font.weight: Font.DemiBold
                                    }

                                    Item { Layout.fillWidth: true }

                                    Label {
                                        text: "0 已加载"
                                        color: Theme.subtle
                                        font.pixelSize: Theme.microSize
                                        font.family: Theme.fontMono
                                    }
                                }

                                GridLayout {
                                    Layout.fillWidth: true
                                    columns: 2
                                    columnSpacing: Theme.space4
                                    rowSpacing: Theme.space2

                                    Label { text: "扫描目录"; color: Theme.muted; font.pixelSize: Theme.smallSize }
                                    Label {
                                        Layout.fillWidth: true
                                        text: app.modsDir
                                        color: Theme.textSecondary
                                        font.pixelSize: Theme.smallSize
                                        font.family: Theme.fontMono
                                        wrapMode: Text.WrapAnywhere
                                    }

                                    Label { text: "目录结构"; color: Theme.muted; font.pixelSize: Theme.smallSize }
                                    Label {
                                        Layout.fillWidth: true
                                        text: "manifest.json + Main.qml"
                                        color: Theme.textSecondary
                                        font.pixelSize: Theme.smallSize
                                        font.family: Theme.fontMono
                                    }

                                    Label { text: "隔离策略"; color: Theme.muted; font.pixelSize: Theme.smallSize }
                                    Label {
                                        Layout.fillWidth: true
                                        text: "独立卡片宿主加载，异常自动降级不影响主界面"
                                        color: Theme.muted
                                        font.pixelSize: Theme.smallSize
                                        wrapMode: Text.WordWrap
                                    }
                                }
                            }
                        }

                        // Quiet empty list placeholder
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            radius: Theme.radius
                            color: Theme.surface

                            ColumnLayout {
                                anchors.centerIn: parent
                                spacing: Theme.space2

                                LineIcon {
                                    Layout.alignment: Qt.AlignHCenter
                                    name: "layers"
                                    size: 24
                                    strokeWidth: 1.25
                                    color: Theme.subtle
                                }

                                Label {
                                    Layout.alignment: Qt.AlignHCenter
                                    text: "未发现已安装的 Mod 卡片"
                                    color: Theme.muted
                                    font.pixelSize: Theme.bodySize
                                }

                                Label {
                                    Layout.alignment: Qt.AlignHCenter
                                    text: "将卡片目录放入扫描目录后，可在「添加卡片」中选用"
                                    color: Theme.subtle
                                    font.pixelSize: Theme.smallSize
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
