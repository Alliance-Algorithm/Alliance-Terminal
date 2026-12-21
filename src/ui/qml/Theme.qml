pragma Singleton
import QtQuick

QtObject {
    readonly property color background: "#080c12"
    readonly property color panel: "#101720"
    readonly property color panelAlt: "#151f2b"
    readonly property color panelBorder: "#223042"
    readonly property color reservedBg: "#0c121a"
    readonly property color reservedBorder: "#1d2a3a"

    readonly property color text: "#e9f0f7"
    readonly property color muted: "#8aa0b8"
    readonly property color subtle: "#55687d"

    readonly property color accent: "#4cc2ff"
    readonly property color good: "#4fd18b"
    readonly property color warn: "#f4b942"
    readonly property color bad: "#ff5a5f"
    readonly property color lowHp: "#f5c542"
    readonly property color destroyed: "#3c4a5a"

    // Faction palette:
    // Blue perspective: ally = blue, enemy = red
    // Red perspective:  ally = red,  enemy = blue
    readonly property color factionBlue: "#3aa0ff"
    readonly property color factionRed: "#ff4d57"

    function allyColor(isRedPerspective) {
        return isRedPerspective ? factionRed : factionBlue
    }

    function enemyColor(isRedPerspective) {
        return isRedPerspective ? factionBlue : factionRed
    }

    readonly property int spacing: 10
    readonly property int radius: 8
    readonly property int titleSize: 18
    readonly property int bodySize: 13
    readonly property int smallSize: 11
}
