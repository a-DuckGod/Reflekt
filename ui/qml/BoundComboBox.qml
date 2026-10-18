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
}
