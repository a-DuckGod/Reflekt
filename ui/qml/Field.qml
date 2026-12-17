import QtQuick
import QtQuick.Controls

// Text input in the theme's shape: rounded, a hairline border that answers hover and
// focus, and a red one while `invalid` (set it from a live check of `text`).
TextField {
    id: f
    property bool invalid: false
    implicitHeight: 36
    leftPadding: 10
    rightPadding: 10
    color: Theme.text
    placeholderTextColor: Theme.text3
    selectionColor: Theme.accentFill
    selectedTextColor: Theme.textOnAccent
    font.family: Theme.fontFamily
    font.pixelSize: Theme.body
    background: Rectangle {
        radius: Theme.radiusControl
        color: Theme.surfaceSolid
        border.width: 1
        border.color: f.invalid ? Theme.err : f.activeFocus ? Theme.accent : f.hovered ? Theme.borderStrong : Theme.border
        Behavior on border.color { ColorAnimation { duration: Theme.fast } }
    }
}
