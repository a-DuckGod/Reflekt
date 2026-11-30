import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Slider with a label, a value read-out and words at both ends.
ColumnLayout {
    id: ls
    property string label
    property alias value: slider.value
    property alias from: slider.from
    property alias to: slider.to
    property alias stepSize: slider.stepSize
    property string leftText
    property string rightText
    property string valueText: Math.round(slider.value)
    signal moved()
    spacing: 2
    RowLayout {
        Layout.fillWidth: true
        Text { text: ls.label; color: Theme.text; font.pixelSize: Theme.body; font.family: Theme.fontFamily; font.weight: Font.DemiBold; Layout.fillWidth: true }
        Text { text: ls.valueText; color: Theme.text2; font.pixelSize: Theme.caption; font.family: Theme.fontFamily }
    }
    Slider {
        id: slider
        Layout.fillWidth: true
        from: 0; to: 100; stepSize: 1
        Accessible.name: ls.label
        onMoved: ls.moved()
        background: Rectangle {
            x: slider.leftPadding
            y: slider.topPadding + slider.availableHeight / 2 - height / 2
            width: slider.availableWidth
            height: 4
            radius: 2
            color: Theme.border
            Rectangle { width: slider.visualPosition * parent.width; height: parent.height; radius: 2; color: Theme.accent }
        }
        handle: Rectangle {
            x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
            y: slider.topPadding + slider.availableHeight / 2 - height / 2
            width: 18; height: 18; radius: 9
            color: Theme.surfaceSolid
            border.width: 2
            border.color: slider.visualFocus ? Theme.text : Theme.accent
            scale: slider.pressed ? 1.12 : 1
            Behavior on scale { NumberAnimation { duration: Theme.fast } }
        }
    }
    RowLayout {
        Layout.fillWidth: true
        Text { text: ls.leftText; color: Theme.text3; font.pixelSize: Theme.caption; font.family: Theme.fontFamily }
        Item { Layout.fillWidth: true }
        Text { text: ls.rightText; color: Theme.text3; font.pixelSize: Theme.caption; font.family: Theme.fontFamily }
    }
}
