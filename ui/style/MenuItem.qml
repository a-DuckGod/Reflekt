import QtQuick
import QtQuick.Controls.impl
import QtQuick.Templates as T
import Reflekt.Ui

T.MenuItem {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding,
                             implicitIndicatorHeight + topPadding + bottomPadding)

    leftPadding: 12
    rightPadding: 12
    topPadding: 0
    bottomPadding: 0
    spacing: 8
    font.family: Theme.fontFamily
    font.pixelSize: Theme.body

    contentItem: Text {
        readonly property real arrowPadding: control.subMenu && control.arrow ? control.arrow.width + control.spacing : 0
        readonly property real indicatorPadding: control.checkable && control.indicator ? control.indicator.width + control.spacing : 0
        leftPadding: !control.mirrored ? indicatorPadding : arrowPadding
        rightPadding: control.mirrored ? indicatorPadding : arrowPadding
        text: control.text
        font: control.font
        color: !control.enabled ? Theme.text3 : control.highlighted ? Theme.text : Theme.text
        elide: Text.ElideRight
        verticalAlignment: Text.AlignVCenter
    }

    indicator: Icon {
        x: control.mirrored ? control.width - width - control.rightPadding : control.leftPadding
        y: control.topPadding + (control.availableHeight - height) / 2
        visible: control.checkable && control.checked
        name: "check"
        size: 12
        width: 14
        color: Theme.accentText
    }

    arrow: Icon {
        x: control.mirrored ? control.leftPadding : control.width - width - control.rightPadding
        y: control.topPadding + (control.availableHeight - height) / 2
        visible: control.subMenu
        name: "chevronRight"
        size: 10
        width: 12
        color: Theme.text3
    }

    background: Rectangle {
        implicitWidth: 200
        implicitHeight: 32
        radius: 5
        color: control.down ? Theme.pressedSolid : control.highlighted ? Theme.hoverSolid : "transparent"
    }
}
