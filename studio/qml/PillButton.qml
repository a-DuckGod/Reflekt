import QtQuick
import QtQuick.Controls

// Button with the three kinds from the design spec: primary, secondary, ghost.
Button {
    id: b
    property string kind: "secondary"
    property color tint: Theme.accent
    property bool compact: false
    implicitHeight: compact ? 28 : Theme.controlHeight
    leftPadding: compact ? 10 : 14
    rightPadding: compact ? 10 : 14
    font.pixelSize: compact ? Theme.caption : Theme.body
    font.family: Theme.fontFamily
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    Accessible.name: text

    contentItem: Text {
        text: b.text
        font: b.font
        color: !b.enabled ? Theme.text3 : b.kind === "primary" ? Theme.textOnAccent : Theme.text
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    background: Rectangle {
        radius: Theme.radiusControl
        color: b.kind === "primary" ? (b.enabled ? (b.down ? Qt.darker(b.tint, 1.15) : b.hovered ? Qt.lighter(b.tint, 1.08) : b.tint) : Theme.border)
             : b.kind === "ghost" ? (b.down ? Theme.border : b.hovered ? Theme.hover : "transparent")
             : (b.down ? Theme.border : b.hovered ? Theme.hover : Theme.surfaceSolid)
        border.width: b.kind === "secondary" ? 1 : 0
        border.color: Theme.border
        Behavior on color { enabled: b.hovered || b.down; ColorAnimation { duration: Theme.fast } }  // not on theme switches
        Rectangle {  // focus ring
            anchors.fill: parent
            anchors.margins: -3
            radius: Theme.radiusControl + 3
            color: "transparent"
            border.width: 2
            border.color: Theme.accent
            visible: b.visualFocus
        }
    }
}
