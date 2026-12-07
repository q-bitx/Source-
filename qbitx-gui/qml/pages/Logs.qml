import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import "../components" 1.0
import "../theme" 1.0

Page {
    id: logsPage
    background: Rectangle { color: "transparent" }

    property bool atTop: true

    function refresh() {
        Qt.callLater(scrollView.scrollToTop)
    }

    QbxPageLayout {
        anchors.fill: parent

        RowLayout {
            Layout.fillWidth: true
            QbxSectionTitle { text: "Logs" }
            Item { Layout.fillWidth: true }
            QbxButton {
                text: "Copy all"
                compact: true
                onClicked: logManager.copyToClipboard()
            }
            QbxButton {
                text: "Open folder"
                compact: true
                onClicked: logManager.openLogsFolder()
            }
            QbxButton {
                text: "Clear"
                compact: true
                onClicked: logManager.clear()
            }
        }

        QbxCard {
            Layout.fillWidth: true
            Layout.fillHeight: true
            title: "Application log · newest first"

            ScrollView {
                id: scrollView
                Layout.fillWidth: true
                Layout.preferredHeight: 400
                clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                TextArea {
                    id: logArea
                    width: scrollView.availableWidth
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.WrapAnywhere
                    font.pixelSize: 12
                    font.family: "Consolas,Courier New,monospace"
                    color: QbxTheme.textPrimary
                    text: logManager ? logManager.logText : ""
                    background: Rectangle {
                        color: QbxTheme.bgInput
                        radius: QbxTheme.radiusSmall
                        border.color: QbxTheme.border
                    }

                    Connections {
                        target: logManager
                        function onLogTextChanged() {
                            if (logsPage.atTop)
                                Qt.callLater(scrollView.scrollToTop)
                        }
                    }
                }

                Component.onCompleted: {
                    if (contentItem) {
                        contentItem.contentYChanged.connect(updateAtTop)
                        contentItem.contentHeightChanged.connect(updateAtTop)
                    }
                }

                function updateAtTop() {
                    if (!contentItem) return
                    var fy = contentItem.contentY
                    logsPage.atTop = fy <= 2
                }

                function scrollToTop() {
                    if (!contentItem) return
                    contentItem.contentY = 0
                }
            }
        }
    }
}
