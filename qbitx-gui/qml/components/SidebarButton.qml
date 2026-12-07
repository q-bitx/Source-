import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

Button {
    id: control
    property bool active: false
    Layout.fillWidth: true
    Layout.preferredHeight: 46
    leftPadding: 16
    rightPadding: 14
    hoverEnabled: true
    background: Rectangle {
        radius: 11
        color: control.active ? "#1d365a" : (control.hovered ? QbxTheme.bgHover : "transparent")
        Behavior on color { ColorAnimation { duration: 180 } }
        border.width: control.visualFocus ? 1 : 0
        border.color: QbxTheme.accentGlow
        Rectangle {
            width: 3; height: 20; radius: 2
            anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
            color: QbxTheme.accent
            opacity: control.active ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: 180 } }
        }
    }
    contentItem: Row {
        spacing: 12
        Canvas {
            id: symbol
            width: 20; height: 20
            anchors.verticalCenter: parent.verticalCenter
            property color ink: control.active ? QbxTheme.accentGlow : QbxTheme.textSecondary
            onInkChanged: requestPaint()
            onPaint: {
                var c=getContext("2d"); c.reset(); c.strokeStyle=ink; c.lineWidth=1.5; c.lineCap="round"; c.lineJoin="round"
                c.beginPath()
                switch(control.text) {
                case "Dashboard": c.strokeRect(2,2,6,6); c.strokeRect(12,2,6,6); c.strokeRect(2,12,6,6); c.strokeRect(12,12,6,6); break
                case "Wallets": c.strokeRect(2,5,16,12); c.strokeRect(12,9,6,5); c.moveTo(3,5); c.lineTo(15,2); break
                case "Addresses": c.strokeRect(3,2,14,16); c.moveTo(7,7); c.lineTo(13,7); c.moveTo(7,11); c.lineTo(13,11); break
                case "Send": c.moveTo(2,9); c.lineTo(18,2); c.lineTo(12,18); c.lineTo(9,11); c.closePath(); c.moveTo(9,11); c.lineTo(18,2); break
                case "History": c.arc(10,10,8,-0.5,4.5); c.moveTo(10,5); c.lineTo(10,10); c.lineTo(14,12); break
                case "Logs": c.strokeRect(2,3,16,14); c.moveTo(5,7); c.lineTo(8,10); c.lineTo(5,13); c.moveTo(11,13); c.lineTo(15,13); break
                default: c.arc(10,10,7,0,Math.PI*2); c.moveTo(13,10); c.arc(10,10,3,0,Math.PI*2); break
                }
                c.stroke()
            }
        }
        Text {
            text: control.text
            color: control.active ? QbxTheme.textPrimary : QbxTheme.textSecondary
            font.pixelSize: 14
            font.weight: control.active ? Font.DemiBold : Font.Medium
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
