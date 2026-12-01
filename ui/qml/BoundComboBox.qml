import QtQuick
import QtQuick.Controls

// ComboBox whose selection follows a value from the app. Bind `boundIndex`, not
// `currentIndex`: when the model changes (e.g. its item names are re-translated
// after a language switch) Qt resets currentIndex and drops a plain binding, so
// the box showed the first item ("Errors") instead of the saved setting.
ComboBox {
    id: c
    property int boundIndex: 0
    currentIndex: boundIndex
    onBoundIndexChanged: currentIndex = boundIndex
    onModelChanged: Qt.callLater(() => { c.currentIndex = Qt.binding(() => c.boundIndex) })

    // The same shape as Field, so a form's inputs line up.
    implicitHeight: 36
    font.family: Theme.fontFamily
    font.pixelSize: Theme.body
    background: Rectangle {
        implicitWidth: 120
        radius: Theme.radiusControl
        color: c.down ? Theme.pressedSolid : c.hovered ? Theme.hoverSolid : Theme.surfaceSolid
        border.width: 1
        border.color: c.visualFocus || c.popup.visible ? Theme.accent : c.hovered ? Theme.borderStrong : Theme.border
        Behavior on border.color { ColorAnimation { duration: Theme.fast } }
    }
}
