import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

Item {
    id: root

    default property alias content: contentColumn.data

    readonly property int contentWidth: Math.max(0, width - QbxTheme.pagePadding * 2)
    readonly property int columnWidth: Math.min(QbxTheme.contentMaxWidth, contentWidth)

    ScrollView {
        id: pageScroll
        padding: QbxTheme.pagePadding
        anchors.fill: parent
        clip: true
        contentWidth: availableWidth
        contentHeight: contentColumn.implicitHeight
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        ColumnLayout {
            id: contentColumn
            width: root.columnWidth
            x: 0
            y: 0
            spacing: 20
        }
    }
}
