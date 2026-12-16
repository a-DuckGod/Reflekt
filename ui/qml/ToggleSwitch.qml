import QtQuick
import QtQuick.Controls

// On/off switch whose knob always stays inside its pill. The Basic style's 28-px knob sticks
// out of a 16-px track and leaves an accent sliver next to it. The label is a separate Text
// item beside it (so there is no contentItem): set Accessible.name to that label's text.
// Space toggles it and the window's FocusOverlay draws the keyboard focus ring.
Switch {
    id: sw
    implicitWidth: 40
    implicitHeight: 24
    padding: 0
    spacing: 0
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus

    indicator: Rectangle {
        id: track
        width: 40; height: 20
        x: 0
        y: Math.round((sw.height - height) / 2)
        radius: height / 2
        opacity: sw.enabled ? 1 : 0.45
        color: sw.checked ? (sw.down ? Qt.darker(Theme.accentFill, 1.15) : sw.hovered ? Qt.lighter(Theme.accentFill, 1.08) : Theme.accentFill)
                          : (sw.down ? Theme.border : sw.hovered ? Theme.hover : "transparent")
        border.width: sw.checked ? 0 : 1
        border.color: sw.hovered && !sw.checked ? Theme.text2 : Theme.text3
        Behavior on color { enabled: sw.hovered || sw.down; ColorAnimation { duration: Theme.fast } }  // not on theme switches

        Rectangle {
            width: 12; height: 12; radius: 6
            x: sw.checked ? track.width - width - 4 : 4
            y: 4
            color: sw.checked ? Theme.textOnAccent : Theme.text2
            Behavior on x { NumberAnimation { duration: Theme.fast; easing.type: Theme.ease } }
        }
    }
    contentItem: Item {}
}
