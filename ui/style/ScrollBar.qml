import QtQuick
import QtQuick.Templates as T
import Reflekt.Ui

// A slim rounded bar that widens under the mouse and fades away when scrolling stops.
T.ScrollBar {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding)

    padding: 2
    visible: control.policy !== T.ScrollBar.AlwaysOff
    minimumSize: orientation === Qt.Horizontal ? height / width : width / height

    contentItem: Rectangle {
        readonly property bool wide: control.hovered || control.pressed
        implicitWidth: control.interactive ? (wide ? 8 : 4) : 2
        implicitHeight: control.interactive ? (wide ? 8 : 4) : 2
        Behavior on implicitWidth { NumberAnimation { duration: Theme.fast } }
        Behavior on implicitHeight { NumberAnimation { duration: Theme.fast } }
        radius: Math.min(width, height) / 2
        color: control.pressed ? Theme.text2 : Theme.text3
        opacity: 0.0

        states: State {
            name: "active"
            when: control.policy === T.ScrollBar.AlwaysOn || (control.active && control.size < 1.0)
            PropertyChanges { control.contentItem.opacity: 0.7 }
        }
        transitions: Transition {
            from: "active"
            SequentialAnimation {
                PauseAnimation { duration: 600 }
                NumberAnimation { target: control.contentItem; duration: 200; property: "opacity"; to: 0.0 }
            }
        }
    }
}
