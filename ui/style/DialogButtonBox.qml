import QtQuick
import QtQuick.Templates as T
import Reflekt.Ui

// Dialog buttons as pills on the right; the accepting one is the primary (accent) button.
T.DialogButtonBox {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding)
    contentWidth: (contentItem as ListView)?.contentWidth

    spacing: 8
    padding: 20
    topPadding: 12
    alignment: Qt.AlignRight

    delegate: T.Button {
        id: b
        readonly property bool primary: T.DialogButtonBox.buttonRole === T.DialogButtonBox.AcceptRole
                                        || T.DialogButtonBox.buttonRole === T.DialogButtonBox.YesRole
        implicitWidth: Math.max(88, label.implicitWidth + 32)
        implicitHeight: Theme.controlHeight
        font.family: Theme.fontFamily
        font.pixelSize: Theme.body
        contentItem: Text {
            id: label
            text: b.text
            font: b.font
            color: b.primary ? Theme.textOnAccent : Theme.text
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: height / 2
            color: b.primary ? (b.down ? Qt.darker(Theme.accentFill, 1.15) : b.hovered ? Qt.lighter(Theme.accentFill, 1.08) : Theme.accentFill)
                             : (b.down ? Theme.pressedSolid : b.hovered ? Theme.hoverSolid : Theme.surfaceSolid)
            border.width: b.primary ? 0 : 1
            border.color: b.visualFocus ? Theme.accent : Theme.border
        }
    }

    contentItem: ListView {
        implicitWidth: contentWidth
        model: control.contentModel
        spacing: control.spacing
        orientation: ListView.Horizontal
        boundsBehavior: Flickable.StopAtBounds
        snapMode: ListView.SnapToItem
    }

    background: Item { implicitHeight: Theme.controlHeight }
}
