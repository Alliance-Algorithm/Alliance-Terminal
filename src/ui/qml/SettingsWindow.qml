import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "."

Window {
    id: root
    width: 720
    height: 520
    minimumWidth: 620
    minimumHeight: 440
    visible: app.settingsWindowVisible
    color: Theme.background
    title: qsTr("Alliance Terminal - 设置")

    property int currentSection: 0
    property string selectedClientId: app.clientId

    readonly property var sections: [
        { key: "connection", title: qsTr("连接设置") },
        { key: "window", title: qsTr("窗口设置") }
    ]

    readonly property var windowModes: [
        {
            value: "windowed",
            title: qsTr("自由窗口"),
            desc: qsTr("保留系统标题栏与边框，可自由缩放")
        },
        {
            value: "borderless_fullscreen",
            title: qsTr("无边框全屏"),
            desc: qsTr("隐藏标题栏与边框并占满屏幕")
        }
    ]

    onVisibleChanged: {
        if (visible) {
            if (app.clientId.length > 0) {
                selectedClientId = app.clientId
            }
            raise()
            requestActivate()
        }
    }

    Connections {
        target: app
        function onSnapshotChanged() {
            if (!app.clientIdPending && root.selectedClientId.length === 0 && app.clientId.length > 0) {
                root.selectedClientId = app.clientId
            }
        }
    }

    onClosing: function(close) {
        close.accepted = false
        app.settingsWindowVisible = false
    }

    function clientIdLabel(idText) {
        switch (idText) {
        case "1": return qsTr("1 · 红重装")
        case "3": return qsTr("3 · 红步兵")
        case "4": return qsTr("4 · 红步兵")
        case "6": return qsTr("6 · 红空中")
        case "101": return qsTr("101 · 蓝重装")
        case "103": return qsTr("103 · 蓝步兵")
        case "104": return qsTr("104 · 蓝步兵")
        case "106": return qsTr("106 · 蓝空中")
        default: return idText
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 14
        spacing: 12

        // Left sidebar: setting categories
        Rectangle {
            Layout.preferredWidth: 160
            Layout.fillHeight: true
            color: Theme.panel
            radius: Theme.radius
            border.color: Theme.panelBorder

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 8
                spacing: 6

                Label {
                    Layout.leftMargin: 6
                    Layout.topMargin: 4
                    Layout.bottomMargin: 2
                    text: qsTr("设置")
                    color: Theme.text
                    font.pixelSize: Theme.bodySize
                    font.bold: true
                }

                Repeater {
                    model: root.sections

                    delegate: Rectangle {
                        required property int index
                        required property var modelData
                        readonly property bool selected: root.currentSection === index

                        Layout.fillWidth: true
                        height: 36
                        radius: 6
                        color: selected
                               ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.2)
                               : (navArea.containsMouse ? "#1b2838" : Theme.panelAlt)
                        border.color: selected ? Theme.accent : Theme.panelBorder

                        Label {
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left
                            anchors.leftMargin: 12
                            anchors.right: parent.right
                            anchors.rightMargin: 12
                            text: modelData.title
                            color: selected ? Theme.text : Theme.muted
                            font.pixelSize: Theme.bodySize
                            font.bold: selected
                            elide: Text.ElideRight
                        }

                        MouseArea {
                            id: navArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.currentSection = index
                        }
                    }
                }

                Item { Layout.fillHeight: true }
            }
        }

        // Right content area
        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: root.currentSection

            // Page 0: 连接设置
            ScrollView {
                id: connScroll
                clip: true
                contentWidth: availableWidth

                ColumnLayout {
                    width: connScroll.availableWidth
                    spacing: 14

                    Label {
                        text: qsTr("连接设置")
                        color: Theme.text
                        font.pixelSize: Theme.titleSize
                        font.bold: true
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: cidCol.implicitHeight + 24
                        color: Theme.panel
                        radius: Theme.radius
                        border.color: Theme.panelBorder

                        ColumnLayout {
                            id: cidCol
                            anchors.fill: parent
                            anchors.margins: 12
                            spacing: 10

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                Label {
                                    text: qsTr("ClientID（当前生效）：")
                                    color: Theme.muted
                                    font.pixelSize: Theme.bodySize
                                }
                                Label {
                                    text: app.clientId.length > 0 ? root.clientIdLabel(app.clientId) : "--"
                                    color: Theme.text
                                    font.pixelSize: Theme.bodySize
                                    font.bold: true
                                }
                                Item { Layout.fillWidth: true }
                                Label {
                                    text: app.linkState === "active" ? qsTr("通信进程已连接") : qsTr("未连接")
                                    color: app.linkState === "active" ? Theme.good : Theme.warn
                                    font.pixelSize: Theme.smallSize
                                }
                            }

                            GridLayout {
                                Layout.fillWidth: true
                                columns: 4
                                columnSpacing: 8
                                rowSpacing: 8

                                Repeater {
                                    model: app.validClientIds

                                    delegate: Rectangle {
                                        required property string modelData
                                        readonly property bool isSelected: root.selectedClientId === modelData
                                        readonly property bool isActive: app.clientId === modelData
                                        readonly property bool isRed: modelData === "1" || modelData === "3"
                                                                      || modelData === "4" || modelData === "6"
                                        Layout.fillWidth: true
                                        height: 36
                                        radius: 6
                                        color: isSelected
                                               ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.22)
                                               : Theme.panelAlt
                                        border.color: isSelected
                                                      ? Theme.accent
                                                      : isActive ? (isRed ? Theme.factionRed : Theme.factionBlue)
                                                                 : Theme.panelBorder
                                        border.width: isSelected || isActive ? 1.5 : 1

                                        Label {
                                            anchors.centerIn: parent
                                            text: root.clientIdLabel(modelData)
                                            color: Theme.text
                                            font.pixelSize: Theme.smallSize
                                            font.bold: isSelected || isActive
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            enabled: !app.clientIdPending
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: root.selectedClientId = modelData
                                        }
                                    }
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 10

                                Label {
                                    Layout.fillWidth: true
                                    text: app.clientIdStatus.length > 0
                                          ? app.clientIdStatus
                                          : qsTr("提交后等待通信进程确认生效，主界面再切换视角与阵营色。")
                                    color: app.clientIdPending ? Theme.warn : Theme.muted
                                    font.pixelSize: Theme.smallSize
                                    wrapMode: Text.WordWrap
                                }

                                Button {
                                    text: app.clientIdPending ? qsTr("切换中...") : qsTr("应用")
                                    enabled: !app.clientIdPending
                                             && app.linkState === "active"
                                             && root.selectedClientId.length > 0
                                             && root.selectedClientId !== app.clientId
                                    onClicked: app.requestClientId(root.selectedClientId)
                                }
                            }
                        }
                    }

                    Label {
                        text: qsTr("运行信息")
                        color: Theme.text
                        font.pixelSize: 15
                        font.bold: true
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: infoGrid.implicitHeight + 24
                        color: Theme.panel
                        radius: Theme.radius
                        border.color: Theme.panelBorder

                        GridLayout {
                            id: infoGrid
                            anchors.fill: parent
                            anchors.margins: 12
                            columns: 2
                            columnSpacing: 20
                            rowSpacing: 8

                            Label { text: qsTr("协议版本"); color: Theme.muted; font.pixelSize: Theme.smallSize }
                            Label {
                                text: app.protocolRev.length > 0 ? app.protocolRev : "--"
                                color: Theme.text
                                font.pixelSize: Theme.smallSize
                                Layout.fillWidth: true
                            }

                            Label { text: qsTr("能力位"); color: Theme.muted; font.pixelSize: Theme.smallSize }
                            Label {
                                text: app.capabilitiesText
                                color: Theme.text
                                font.pixelSize: Theme.smallSize
                                Layout.fillWidth: true
                            }

                            Label { text: qsTr("本机 IP"); color: Theme.muted; font.pixelSize: Theme.smallSize }
                            Label {
                                text: app.localIp
                                color: Theme.text
                                font.pixelSize: Theme.smallSize
                                Layout.fillWidth: true
                            }

                            Label { text: qsTr("UI socket"); color: Theme.muted; font.pixelSize: Theme.smallSize }
                            Label {
                                text: app.socketPath
                                color: Theme.text
                                font.pixelSize: Theme.smallSize
                                elide: Text.ElideMiddle
                                Layout.fillWidth: true
                            }

                            Label { text: qsTr("UI 目录"); color: Theme.muted; font.pixelSize: Theme.smallSize }
                            Label {
                                text: app.uiDir
                                color: Theme.text
                                font.pixelSize: Theme.smallSize
                                elide: Text.ElideMiddle
                                Layout.fillWidth: true
                            }

                            Label { text: qsTr("前端版本"); color: Theme.muted; font.pixelSize: Theme.smallSize }
                            Label {
                                text: app.appVersion
                                color: Theme.text
                                font.pixelSize: Theme.smallSize
                                Layout.fillWidth: true
                            }

                            Label { text: qsTr("托盘"); color: Theme.muted; font.pixelSize: Theme.smallSize }
                            Label {
                                text: app.trayAvailable ? qsTr("可用") : qsTr("不可用")
                                color: app.trayAvailable ? Theme.good : Theme.warn
                                font.pixelSize: Theme.smallSize
                                Layout.fillWidth: true
                            }
                        }
                    }

                    Item { Layout.fillHeight: true }
                }
            }

            // Page 1: 窗口设置
            ColumnLayout {
                spacing: 14

                Label {
                    text: qsTr("窗口设置")
                    color: Theme.text
                    font.pixelSize: Theme.titleSize
                    font.bold: true
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: winSizeCol.implicitHeight + 24
                    color: Theme.panel
                    radius: Theme.radius
                    border.color: Theme.panelBorder

                    ColumnLayout {
                        id: winSizeCol
                        anchors.fill: parent
                        anchors.margins: 12
                        spacing: 10

                        Label {
                            text: qsTr("窗口大小")
                            color: Theme.text
                            font.pixelSize: Theme.bodySize
                            font.bold: true
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            Repeater {
                                model: root.windowModes

                                delegate: Rectangle {
                                    required property var modelData
                                    readonly property bool isSelected: app.windowMode === modelData.value

                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    implicitHeight: modeTextCol.implicitHeight + 20
                                    radius: 6
                                    color: isSelected
                                           ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.22)
                                           : (modeArea.containsMouse ? "#1b2838" : Theme.panelAlt)
                                    border.color: isSelected ? Theme.accent : Theme.panelBorder
                                    border.width: isSelected ? 1.5 : 1

                                    ColumnLayout {
                                        id: modeTextCol
                                        anchors.fill: parent
                                        anchors.margins: 10
                                        spacing: 4

                                        Label {
                                            text: modelData.title
                                            color: Theme.text
                                            font.pixelSize: Theme.bodySize
                                            font.bold: isSelected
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
                                        id: modeArea
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            app.windowMode = modelData.value
                                            Qt.callLater(function() {
                                                if (root.visible) {
                                                    root.raise()
                                                    root.requestActivate()
                                                }
                                            })
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                Item { Layout.fillHeight: true }
            }
        }
    }
}
