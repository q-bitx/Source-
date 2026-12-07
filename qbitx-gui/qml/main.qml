import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import QBitX 1.0
import "components" 1.0
import "pages" as Pages
import "theme" 1.0

ApplicationWindow {
    id: window
    width: 1280
    height: 820
    minimumWidth: 960
    minimumHeight: 640
    visible: true
    title: "Q-BitX Wallet"
    color: QbxTheme.bgApp

    palette.window: QbxTheme.bgContent
    palette.windowText: QbxTheme.textPrimary
    palette.base: QbxTheme.bgInput
    palette.alternateBase: QbxTheme.bgCard
    palette.text: QbxTheme.textPrimary
    palette.button: QbxTheme.bgInput
    palette.buttonText: QbxTheme.textPrimary
    palette.highlight: QbxTheme.accent
    palette.highlightedText: "#ffffff"
    palette.mid: QbxTheme.textMuted
    palette.dark: QbxTheme.border
    palette.light: QbxTheme.borderLight
    font.family: "Segoe UI"
    property int currentPage: 0
    property bool shutdownRequested: false
    property bool reindexOffered: nodeManager.reindexRequired

    function showCoreError() {
        if (nodeManager.startupError.length > 0)
            coreErrorDialog.open()
    }

    Component.onCompleted: showCoreError()

    Connections {
        target: nodeManager
        function onStartupErrorChanged() {
            if (nodeManager.startupError.length > 0)
                showCoreError()
            else
                coreErrorDialog.close()
        }
    }

    Dialog {
        id: coreErrorDialog
        modal: true
        title: "Core startup error"
        anchors.centerIn: parent
        width: Math.min(600, window.width - 32)
        contentItem: ColumnLayout {
            Label {
                Layout.fillWidth: true
                color: QbxTheme.textPrimary
                text: nodeManager.startupError
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
            }
            RowLayout {
                QbxButton {
                    visible: window.reindexOffered
                    text: "Reindex Blockchain"
                    onClicked: {
                        coreErrorDialog.close()
                        reindexConfirmation.open()
                    }
                }
                QbxButton { text: "Close"; onClicked: coreErrorDialog.close() }
            }
        }
    }

    Dialog {
        id: reindexConfirmation
        modal: true
        title: "Reindex Blockchain"
        anchors.centerIn: parent
        width: Math.min(600, window.width - 32)
        contentItem: ColumnLayout {
            Label {
                Layout.fillWidth: true
                color: QbxTheme.textPrimary
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                text: "Core will restart and rebuild the block index and chainstate. Wallet files and existing block files will be kept. Missing blocks may need to be downloaded. This can take a long time."
            }
            RowLayout {
                QbxButton {
                    text: "Begin reindex"
                    primary: true
                    onClicked: {
                        reindexConfirmation.close()
                        nodeManager.requestReindex()
                    }
                }
                QbxButton { text: "Cancel"; onClicked: reindexConfirmation.close() }
            }
        }
    }

    function hideToTray() {
        if (trayManager && trayManager.available)
            trayManager.hideToTray()
        else
            window.visible = false
    }

    function restoreFromTray() {
        window.visible = true
        if (trayManager)
            trayManager.restoreFromTray()
        else {
            window.show()
            window.raise()
            window.requestActivate()
        }
        triggerPageRefresh()
    }

    function exitGracefully() {
        if (nodeManager.reindexing)
            return
        shutdownRequested = true
        window.visible = false
        if (trayManager)
            trayManager.hideTrayIcon()
        if (nodeManager)
            nodeManager.requestGracefulShutdown()
    }

    onClosing: function(close) {
        if (shutdownRequested) {
            close.accepted = true
            return
        }
        close.accepted = false
        closeChoiceDialog.open()
    }

    Connections {
        target: trayManager
        function onOpenRequested() {
            restoreFromTray()
        }
        function onExitRequested() {
            exitGracefully()
        }
    }

    Dialog {
        id: closeChoiceDialog
        modal: true
        anchors.centerIn: parent
        width: Math.min(480, Math.max(420, window.width - 80))
        standardButtons: Dialog.NoButton
        header: null
        footer: null
        padding: 0

        background: Rectangle {
            color: QbxTheme.bgCard
            radius: QbxTheme.radiusMedium
            border.color: QbxTheme.border
            border.width: 1
        }

        contentItem: Item {
            implicitWidth: closeChoiceDialog.width
            implicitHeight: closeDialogBody.implicitHeight + 48

            ColumnLayout {
                id: closeDialogBody
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 24
                spacing: 12

                Text {
                    text: "QBitX Wallet"
                    font.pixelSize: 18
                    font.weight: Font.DemiBold
                    color: QbxTheme.accentGlow
                    Layout.fillWidth: true
                }

                Text {
                    text: "What do you want to do?"
                    font.pixelSize: 14
                    color: QbxTheme.textPrimary
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                    Layout.bottomMargin: 4
                }

                QbxButton {
                    text: "Minimize to tray"
                    primary: true
                    Layout.fillWidth: true
                    Layout.preferredHeight: 44
                    Layout.maximumHeight: 44
                    visible: trayManager && trayManager.available
                    onClicked: {
                        closeChoiceDialog.close()
                        hideToTray()
                    }
                }

                QbxButton {
                    text: "Stop node and exit"
                    enabled: !nodeManager.reindexing
                    primary: !(trayManager && trayManager.available)
                    Layout.fillWidth: true
                    Layout.preferredHeight: 44
                    Layout.maximumHeight: 44
                    onClicked: {
                        closeChoiceDialog.close()
                        exitGracefully()
                    }
                }

                QbxButton {
                    text: "Cancel"
                    compact: true
                    Layout.alignment: Qt.AlignHCenter
                    Layout.topMargin: 4
                    onClicked: closeChoiceDialog.close()
                }
            }
        }
    }

    Connections {
        target: sendPage
        function onTransactionSent(wallet) {
            if (historyPage && historyPage.selectedWallet === wallet)
                historyPage.refresh()
        }
    }

    function triggerPageRefresh() {
        if (currentPage === 0 && dashboardPage) dashboardPage.refresh()
        else if (currentPage === 1 && walletsPage) walletsPage.refresh()
        else if (currentPage === 2 && addressesPage) addressesPage.refresh()
        else if (currentPage === 3 && sendPage) sendPage.refresh()
        else if (currentPage === 4 && historyPage) historyPage.refresh()
        else if (currentPage === 5 && logsPage) logsPage.refresh()
        else if (currentPage === 6 && settingsPage) settingsPage.refresh()
    }

    function triggerRefreshAll() {
        if (dashboardPage) dashboardPage.refresh()
        if (walletsPage) walletsPage.refresh()
        if (addressesPage) addressesPage.refresh()
        if (sendPage) sendPage.refresh()
        if (historyPage) historyPage.refresh()
        if (logsPage) logsPage.refresh()
        if (settingsPage) settingsPage.refresh()
    }

    Connections {
        target: walletManager
        function onLoadedWalletsChanged() {
            if (addressesPage) addressesPage.refresh()
            if (sendPage) sendPage.refresh()
            if (historyPage) historyPage.refresh()
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            Layout.preferredWidth: QbxTheme.sidebarWidth
            Layout.fillHeight: true
            color: QbxTheme.bgSidebar

            Rectangle {
                anchors.right: parent.right
                width: 1
                height: parent.height
                color: QbxTheme.border
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 18
                spacing: 6

                RowLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: 12
                    Layout.bottomMargin: 28
                    spacing: 10

                    Item {
                        Layout.preferredWidth: 48
                        Layout.preferredHeight: 48

                        Image {
                            id: sidebarLogo
                            anchors.fill: parent
                            source: "qrc:/QBitX/assets/sidebar_logo.png"
                            fillMode: Image.PreserveAspectFit
                            smooth: true
                            mipmap: true
                            visible: status === Image.Ready
                        }

                        Rectangle {
                            anchors.fill: parent
                            radius: QbxTheme.radiusSmall
                            visible: sidebarLogo.status !== Image.Ready
                            color: Qt.rgba(QbxTheme.accent.r, QbxTheme.accent.g, QbxTheme.accent.b, 0.2)
                            border.color: QbxTheme.accent
                            border.width: 1

                            Text {
                                anchors.centerIn: parent
                                text: "Q"
                                font.pixelSize: 20
                                font.weight: Font.Bold
                                color: QbxTheme.accentGlow
                                visible: sidebarLogo.status !== Image.Ready
                            }
                        }
                    }

                    ColumnLayout {
                        spacing: 2
                        Layout.fillWidth: true
                        Text {
                            text: "Q-BitX"
                            font.pixelSize: 18
                            font.weight: Font.Bold
                            color: QbxTheme.textPrimary
                        }
                        Text {
                            text: "DESKTOP WALLET"
                            font.letterSpacing: 1.3
                            font.pixelSize: 11
                            color: QbxTheme.textMuted
                        }
                    }
                }

                Text {
                    text: "WORKSPACE"; color: QbxTheme.textMuted
                    font.pixelSize: 10; font.letterSpacing: 1.6
                    Layout.leftMargin: 16; Layout.bottomMargin: 8
                }

                SidebarButton {
                    text: "Dashboard"
                    active: currentPage === 0
                    onClicked: { currentPage = 0; triggerPageRefresh() }
                }
                SidebarButton {
                    text: "Wallets"
                    active: currentPage === 1
                    onClicked: { currentPage = 1; triggerPageRefresh() }
                }
                SidebarButton {
                    text: "Addresses"
                    active: currentPage === 2
                    onClicked: { currentPage = 2; triggerPageRefresh() }
                }
                SidebarButton {
                    text: "Send"
                    active: currentPage === 3
                    onClicked: { currentPage = 3; triggerPageRefresh() }
                }
                SidebarButton {
                    text: "History"
                    active: currentPage === 4
                    onClicked: { currentPage = 4; triggerPageRefresh() }
                }
                SidebarButton {
                    text: "Logs"
                    active: currentPage === 5
                    onClicked: { currentPage = 5; triggerPageRefresh() }
                }

                Item { Layout.fillHeight: true }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 58
                    radius: 12; color: "#121f33"
                    RowLayout {
                        anchors.fill: parent; anchors.margins: 14; spacing: 10
                        Rectangle {
                            width: 7; height: 7; radius: 4
                            color: rpcBootstrap && rpcBootstrap.rpcReady ? QbxTheme.success : QbxTheme.warning
                        }
                        ColumnLayout {
                            spacing: 3
                            Text { text: "LOCAL NODE"; color: QbxTheme.textMuted; font.pixelSize: 9; font.letterSpacing: 1.2 }
                            Text {
                                Accessible.role: Accessible.StaticText
                                Accessible.name: text
                                text: nodeManager.reindexing ? "Reindexing..."
                                      : rpcBootstrap && rpcBootstrap.rpcReady ? "Connected"
                                      : nodeManager.running ? "Starting…" : "Offline"
                                color: QbxTheme.textSecondary; font.pixelSize: 12
                            }
                        }
                        Item { Layout.fillWidth: true }
                    }
                }

                SidebarButton {
                    text: "Settings"
                    active: currentPage === 6
                    onClicked: { currentPage = 6; triggerPageRefresh() }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: QbxTheme.bgContent
            clip: true

            StackLayout {
                anchors.fill: parent
                anchors.margins: 0
                currentIndex: currentPage

                Pages.Dashboard {
                    onVisibleChanged: if (visible) pageEntrance0.restart()
                    NumberAnimation on opacity {
                        id: pageEntrance0
                        from: 0.35; to: 1; duration: 200; easing.type: Easing.OutCubic
                    }
                    id: dashboardPage
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    padding: 0
                }
                Pages.Wallets {
                    onVisibleChanged: if (visible) pageEntrance1.restart()
                    NumberAnimation on opacity {
                        id: pageEntrance1
                        from: 0.35; to: 1; duration: 200; easing.type: Easing.OutCubic
                    }
                    id: walletsPage
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    padding: 0
                }
                Pages.Addresses {
                    onVisibleChanged: if (visible) pageEntrance2.restart()
                    NumberAnimation on opacity {
                        id: pageEntrance2
                        from: 0.35; to: 1; duration: 200; easing.type: Easing.OutCubic
                    }
                    id: addressesPage
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    padding: 0
                }
                Pages.Send {
                    onVisibleChanged: if (visible) pageEntrance3.restart()
                    NumberAnimation on opacity {
                        id: pageEntrance3
                        from: 0.35; to: 1; duration: 200; easing.type: Easing.OutCubic
                    }
                    id: sendPage
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    padding: 0
                }
                Pages.History {
                    onVisibleChanged: if (visible) pageEntrance4.restart()
                    NumberAnimation on opacity {
                        id: pageEntrance4
                        from: 0.35; to: 1; duration: 200; easing.type: Easing.OutCubic
                    }
                    id: historyPage
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    padding: 0
                }
                Pages.Logs {
                    onVisibleChanged: if (visible) pageEntrance5.restart()
                    NumberAnimation on opacity {
                        id: pageEntrance5
                        from: 0.35; to: 1; duration: 200; easing.type: Easing.OutCubic
                    }
                    id: logsPage
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    padding: 0
                }
                Pages.Settings {
                    onVisibleChanged: if (visible) pageEntrance6.restart()
                    NumberAnimation on opacity {
                        id: pageEntrance6
                        from: 0.35; to: 1; duration: 200; easing.type: Easing.OutCubic
                    }
                    id: settingsPage
                    onReindexRequested: reindexConfirmation.open()
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    padding: 0
                }
            }
        }
    }
}
