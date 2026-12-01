import QtQuick
import QtQuick.Templates as T
import QtQuick.Controls.impl
import Reflekt.Ui

// A rounded card over a dimmed window: title, text, and pill buttons on the right.
T.Dialog {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            contentWidth + leftPadding + rightPadding,
                            implicitHeaderWidth,
                            implicitFooterWidth)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             contentHeight + topPadding + bottomPadding
                             + (implicitHeaderHeight > 0 ? implicitHeaderHeight + spacing : 0)
                             + (implicitFooterHeight > 0 ? implicitFooterHeight + spacing : 0))

    padding: 20
    topPadding: 4
    font.family: Theme.fontFamily
    font.pixelSize: Theme.body

    background: PopupSurface { radius: 12 }

    header: Text {
        text: control.title
        visible: control.title !== ""
        elide: Text.ElideRight
        color: Theme.text
        font.family: Theme.fontDisplay
        font.pixelSize: Theme.title
        font.weight: Font.DemiBold
        padding: 20
        bottomPadding: 8
    }

    footer: DialogButtonBox {
        visible: count > 0
    }

    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.medium; easing.type: Easing.OutCubic }
            NumberAnimation { property: "scale"; from: 0.96; to: 1; duration: Theme.medium; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Theme.fast } }

    T.Overlay.modal: Rectangle {
        color: Qt.rgba(0, 0, 0, Theme.dark ? 0.5 : 0.3)
        Behavior on opacity { NumberAnimation { duration: Theme.fast } }
    }
    T.Overlay.modeless: Rectangle { color: "transparent" }
}
