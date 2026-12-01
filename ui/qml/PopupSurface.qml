import QtQuick

// The surface of everything that floats: menus, dropdowns, tooltips, dialogs. Rounded, solid,
// with a thin border and a soft layered shadow (no shader effects, so it is cheap and crisp).
Item {
    id: s
    property int radius: 8
    property color color: Theme.surfaceSolid
    property int shadowSize: 3   // rings of shadow, 0 for none (tooltips use a lighter one)

    Repeater {
        model: s.shadowSize
        delegate: Rectangle {
            required property int index
            readonly property int grow: (index + 1) * 2
            x: -grow; y: -grow + Math.round(grow / 2)
            width: s.width + 2 * grow
            height: s.height + 2 * grow
            radius: s.radius + grow
            color: "transparent"
            border.width: 2
            border.color: Qt.rgba(Theme.shadow.r, Theme.shadow.g, Theme.shadow.b, Theme.shadow.a * (1 - index / s.shadowSize) * 0.9)
        }
    }
    Rectangle {
        anchors.fill: parent
        radius: s.radius
        color: s.color
        border.width: 1
        border.color: Theme.dark ? Qt.rgba(1, 1, 1, 0.10) : Qt.rgba(15/255, 20/255, 30/255, 0.12)
    }
}
