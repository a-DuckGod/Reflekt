pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.impl
import QtQuick.Templates as T
import Reflekt.Ui

// A dropdown shaped like Field, with a chevron and a rounded floating list (the current item ticked).
T.ComboBox {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding,
                             implicitIndicatorHeight + topPadding + bottomPadding)

    leftPadding: padding + (!control.mirrored || !indicator || !indicator.visible ? 0 : indicator.width + spacing)
    rightPadding: padding + (control.mirrored || !indicator || !indicator.visible ? 0 : indicator.width + spacing)
    font.family: Theme.fontFamily
    font.pixelSize: Theme.body

    delegate: T.ItemDelegate {
        id: row
        required property var model
        required property int index
        width: ListView.view.width
        implicitHeight: 32
        leftPadding: 10
        rightPadding: 10
        text: model[control.textRole]
        font: control.font
        highlighted: control.highlightedIndex === index
        hoverEnabled: control.hoverEnabled
        contentItem: Row {
            spacing: 8
            Icon {
                width: 14
                anchors.verticalCenter: parent.verticalCenter
                name: "check"
                size: 12
                color: Theme.accentText
                opacity: control.currentIndex === row.index ? 1 : 0
            }
            Text {
                width: row.availableWidth - 22
                anchors.verticalCenter: parent.verticalCenter
                text: row.text
                font: row.font
                color: Theme.text
                elide: Text.ElideRight
            }
        }
        background: Rectangle {
            radius: 5
            color: row.down ? Theme.pressedSolid : row.highlighted || row.hovered ? Theme.hoverSolid : "transparent"
        }
    }

    indicator: Icon {
        x: control.mirrored ? control.padding + 4 : control.width - width - control.padding - 4
        y: control.topPadding + (control.availableHeight - height) / 2
        name: "chevronDown"
        size: 10
        width: 14
        color: Theme.text2
        opacity: control.enabled ? 1 : 0.4
    }

    contentItem: T.TextField {
        leftPadding: !control.mirrored ? 12 : control.editable && activeFocus ? 3 : 1
        rightPadding: control.mirrored ? 12 : control.editable && activeFocus ? 3 : 1
        topPadding: 6 - control.padding
        bottomPadding: 6 - control.padding
        text: control.editable ? control.editText : control.displayText
        enabled: control.editable
        autoScroll: control.editable
        readOnly: control.down
        inputMethodHints: control.inputMethodHints
        validator: control.validator
        selectByMouse: control.selectTextByMouse
        font: control.font
        color: control.enabled ? Theme.text : Theme.text3
        selectionColor: Theme.accentFill
        selectedTextColor: Theme.textOnAccent
        verticalAlignment: Text.AlignVCenter
    }

    background: Rectangle {
        implicitWidth: 140
        implicitHeight: 36
        radius: Theme.radiusControl
        color: control.down ? Theme.pressedSolid : control.hovered ? Theme.hoverSolid : Theme.surfaceSolid
        border.width: 1
        border.color: control.visualFocus || control.popup.visible ? Theme.accent : control.hovered ? Theme.borderStrong : Theme.border
        visible: !control.flat || control.down
    }

    popup: T.Popup {
        y: control.height + 4
        width: Math.max(control.width, 160)
        height: Math.min(contentItem.implicitHeight + topPadding + bottomPadding, control.Window.height - topMargin - bottomMargin)
        topMargin: 8
        bottomMargin: 8
        padding: 4

        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: control.delegateModel
            currentIndex: control.highlightedIndex
            highlightMoveDuration: 0
        }

        background: PopupSurface { radius: 8 }

        enter: Transition {
            ParallelAnimation {
                NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.fast; easing.type: Easing.OutCubic }
                NumberAnimation { property: "scale"; from: 0.97; to: 1; duration: Theme.fast; easing.type: Easing.OutCubic }
            }
        }
        exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 80 } }
    }
}
