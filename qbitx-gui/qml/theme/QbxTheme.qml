pragma Singleton
import QtQuick

QtObject {
    readonly property color bgApp: "#0a101c"
    readonly property color bgSidebar: "#0b1322"
    readonly property color bgContent: "#0e1726"
    readonly property color bgCard: "#152136"
    readonly property color bgInput: "#192840"
    readonly property color bgHover: "#213451"
    readonly property color bgActive: "#294265"

    readonly property color border: "#293b55"
    readonly property color borderLight: "#456488"

    readonly property color accent: "#4388ff"
    readonly property color accentDim: "#2e6cdb"
    readonly property color accentGlow: "#8ab8ff"

    readonly property color textPrimary: "#edf3ff"
    readonly property color textSecondary: "#a2b3cd"
    readonly property color textMuted: "#7389a8"

    readonly property color success: "#47d8a1"
    readonly property color error: "#ff6b6b"
    readonly property color warning: "#ffc857"
    readonly property color info: "#64b5f6"

    readonly property int radiusSmall: 10
    readonly property int radiusMedium: 16
    readonly property int radiusLarge: 20

    readonly property int pagePadding: 32
    readonly property int pageMargin: pagePadding
    readonly property int contentMaxWidth: 1120
    readonly property int sidebarWidth: 244
    readonly property int controlSpacing: 12
    readonly property int actionButtonHeight: 44
    readonly property int actionButtonMinWidth: 108
    readonly property int cardMinHeight: 220
    readonly property int dashboardCardHeight: 260
    readonly property int labelColumnWidth: 110
    readonly property int formRowHeight: 38
}
