import QtQuick
import QtQuick.Controls

// Button with the three kinds from the design spec: primary, secondary, ghost.
Button {
    id: b
    property string kind: "secondary"
    property color tint: Theme.accentFill
    property bool compact: false
    implicitHeight: compact ? 28 : Theme.controlHeight
    leftPadding: compact ? 10 : 14
    rightPadding: compact ? 10 : 14
    font.pixelSize: compact ? Theme.caption : Theme.body
    font.family: Theme.fontFamily
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    Accessible.name: text

    property string glyph: ""        // optional icon before the text (a Theme.glyph key)
    property bool iconOnly: false    // show only the icon; `text` stays the accessible name and tooltip
    readonly property color ink: !b.enabled ? Theme.text3 : b.kind === "primary" ? Theme.textOnAccent : Theme.text

    contentItem: Item {
        id: content
        readonly property real iconW: b.glyph !== "" ? icon.implicitWidth : 0
        readonly property real gapW: b.glyph !== "" && !b.iconOnly ? 8 : 0
        implicitWidth: iconW + gapW + (b.iconOnly ? 0 : label.implicitWidth)
        implicitHeight: Math.max(icon.implicitHeight, label.implicitHeight)
        // Centred as a group; the label shortens with "…" when the button is narrower.
        readonly property real used: Math.min(implicitWidth, width)
        Icon {
            id: icon
            visible: b.glyph !== ""
            name: b.glyph
            size: b.compact ? 12 : 14
            color: b.ink
            x: (content.width - content.used) / 2
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            id: label
            visible: !b.iconOnly
            x: icon.x + content.iconW + content.gapW
            width: content.used - content.iconW - content.gapW
            text: b.text
            font: b.font
            color: b.ink
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            anchors.verticalCenter: parent.verticalCenter
        }
    }
    background: Rectangle {
        radius: Theme.radiusControl
        color: b.kind === "primary" ? (b.enabled ? (b.down ? Qt.darker(b.tint, 1.15) : b.hovered ? Qt.lighter(b.tint, 1.08) : b.tint) : Theme.border)
             : b.kind === "ghost" ? (b.down ? Theme.border : b.hovered ? Theme.hover : "transparent")
             : (b.down ? Theme.pressedSolid : b.hovered ? Theme.hoverSolid : Theme.surfaceSolid)
        border.width: b.kind === "secondary" ? 1 : 0
        border.color: Theme.border
        Behavior on color { enabled: b.hovered || b.down; ColorAnimation { duration: Theme.fast } }  // not on theme switches
    }
}
