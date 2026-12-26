pragma Singleton
import QtQuick

QtObject {
    // -------------------------------------------------------------------------
    // 1. Typography: clean Latin sans-serif + CJK fallback, strict mono digits
    // -------------------------------------------------------------------------
    function pickFont(candidates, fallback) {
        var installed = Qt.fontFamilies() || []
        for (var i = 0; i < candidates.length; ++i) {
            if (installed.indexOf(candidates[i]) !== -1) {
                return candidates[i]
            }
        }
        return fallback
    }

    readonly property string fontSans: pickFont(
        ["Inter", "Ubuntu Sans", "Ubuntu", "IBM Plex Sans", "Liberation Sans", "Noto Sans", "DejaVu Sans"],
        "sans-serif")
    readonly property string fontMono: pickFont(
        ["JetBrains Mono", "IBM Plex Mono", "Fira Code", "Ubuntu Mono", "Liberation Mono", "DejaVu Sans Mono", "Noto Sans Mono CJK SC"],
        "monospace")

    readonly property int titleSize: 15
    readonly property int bodySize: 13
    readonly property int smallSize: 11
    readonly property int microSize: 10

    // -------------------------------------------------------------------------
    // 2. Unified 4px / 8px spatial grid tokens
    // -------------------------------------------------------------------------
    readonly property int space1: 4
    readonly property int space2: 8
    readonly property int space3: 12
    readonly property int space4: 16
    readonly property int space5: 20
    readonly property int space6: 24
    readonly property int spacing: 8

    readonly property int barHeight: 40
    readonly property int controlHeight: 28
    readonly property int controlHeightLg: 32
    readonly property int badgeHeight: 22

    readonly property int radiusSm: 4
    readonly property int radius: 8
    readonly property int radiusLg: 12

    // -------------------------------------------------------------------------
    // 3. Low-noise neutral surface hierarchy (depth via tone & spacing, not borders)
    // -------------------------------------------------------------------------
    readonly property color background: "#0b0d11"
    readonly property color surface: "#101319"
    readonly property color panel: "#141820"
    readonly property color panelAlt: "#1b202b"
    readonly property color panelHover: "#232a38"
    readonly property color panelActive: "#2a3242"

    readonly property color divider: "#1f2532"
    readonly property color panelBorder: "#1e2430"
    readonly property color borderStrong: "#313b4e"

    // -------------------------------------------------------------------------
    // 4. Neutral text scale
    // -------------------------------------------------------------------------
    readonly property color text: "#eef1f6"
    readonly property color textSecondary: "#b8c0ce"
    readonly property color muted: "#7e889b"
    readonly property color subtle: "#525c6e"

    // -------------------------------------------------------------------------
    // 5. Disciplined functional semantics (restrained saturation)
    // -------------------------------------------------------------------------
    readonly property color accent: "#4ea1f3"
    readonly property color accentHover: "#68b2f8"
    readonly property color accentMuted: Qt.rgba(0.306, 0.631, 0.953, 0.14)
    readonly property color accentDark: "#0b2236"

    readonly property color good: "#3ecf8e"
    readonly property color warn: "#e5a93c"
    readonly property color bad: "#e55353"
    readonly property color destroyed: "#3b4352"

    readonly property color factionBlue: "#4794f0"
    readonly property color factionRed: "#e3545c"

    function allyColor(isRedPerspective) {
        return isRedPerspective ? factionRed : factionBlue
    }

    function enemyColor(isRedPerspective) {
        return isRedPerspective ? factionBlue : factionRed
    }

    function clientIdLabel(idText) {
        switch (idText) {
        case "1": return "01 · 红方英雄"
        case "3": return "03 · 红方步兵"
        case "4": return "04 · 红方步兵"
        case "6": return "06 · 红方空中"
        case "101": return "101 · 蓝方英雄"
        case "103": return "103 · 蓝方步兵"
        case "104": return "104 · 蓝方步兵"
        case "106": return "106 · 蓝方空中"
        default: return idText || "--"
        }
    }

    function clientIdShort(idText) {
        switch (idText) {
        case "1": return "01 英雄"
        case "3": return "03 步兵"
        case "4": return "04 步兵"
        case "6": return "06 空中"
        case "101": return "101 英雄"
        case "103": return "103 步兵"
        case "104": return "104 步兵"
        case "106": return "106 空中"
        default: return idText || "--"
        }
    }

    function gameStageLabel(stage) {
        switch (stage) {
        case 0: return "未开始"
        case 1: return "准备阶段"
        case 2: return "自检阶段"
        case 3: return "5s 倒计时"
        case 4: return "比赛中"
        case 5: return "比赛结算"
        default: return "待机"
        }
    }
}
