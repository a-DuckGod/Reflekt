import QtQuick
import QtQuick.Controls.impl
import QtQuick.Templates as T
import Reflekt.Ui

// A number box shaped like Field: the value in the middle, rounded − and + buttons inside.
T.SpinBox {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            contentItem.implicitWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding,
                             up.implicitIndicatorHeight, down.implicitIndicatorHeight)

    padding: 4
    leftPadding: padding + (down.indicator ? down.indicator.width + 2 : 0)
    rightPadding: padding + (up.indicator ? up.indicator.width + 2 : 0)
    font.family: Theme.fontFamily
    font.pixelSize: Theme.body

    validator: IntValidator {
        locale: control.locale.name
        bottom: Math.min(control.from, control.to)
        top: Math.max(control.from, control.to)
    }

    contentItem: TextInput {
        z: 2
        text: control.displayText
        clip: width < implicitWidth
        font: control.font
        color: control.enabled ? Theme.text : Theme.text3
        selectionColor: Theme.accentFill
        selectedTextColor: Theme.textOnAccent
        horizontalAlignment: Qt.AlignHCenter
        verticalAlignment: Qt.AlignVCenter
        readOnly: !control.editable
        validator: control.validator
        inputMethodHints: control.inputMethodHints
        selectByMouse: true
    }

    component Step: Rectangle {
        property bool plus: false
        property bool pressed: false
        property bool hovered: false
        implicitWidth: 28
        implicitHeight: 28
        y: (control.height - height) / 2
        radius: 5
        color: pressed ? Theme.pressedSolid : hovered ? Theme.hoverSolid : "transparent"
        Rectangle { anchors.centerIn: parent; width: 10; height: 1.5; radius: 1; color: parent.enabled ? Theme.text2 : Theme.text3 }
        Rectangle { visible: parent.plus; anchors.centerIn: parent; width: 1.5; height: 10; radius: 1; color: parent.enabled ? Theme.text2 : Theme.text3 }
    }

    up.indicator: Step {
        plus: true
        x: control.mirrored ? 4 : control.width - width - 4
        pressed: control.up.pressed
        hovered: control.up.hovered
        enabled: control.value < control.to
    }
    down.indicator: Step {
        x: control.mirrored ? control.width - width - 4 : 4
        pressed: control.down.pressed
        hovered: control.down.hovered
        enabled: control.value > control.from
    }

    background: Rectangle {
        implicitWidth: 120
        implicitHeight: 36
        radius: Theme.radiusControl
        color: Theme.surfaceSolid
        border.width: control.activeFocus ? 2 : 1
        border.color: control.activeFocus ? Theme.accent : control.hovered ? Theme.borderStrong : Theme.border
    }
}
