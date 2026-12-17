pragma ComponentBehavior: Bound
import QtQuick

// A row of mutually exclusive choices in one track (Quick | Advanced, Off | HDR10 | HLG).
// The chosen segment is filled with the accent so the active one reads at a glance, also
// on a glass panel; the segments sit a few pixels apart instead of touching.
// It does not change `current` itself: bind `current` and set it from `picked`.
// Keyboard: Tab focuses the control, Left/Right (or Home/End) pick the neighbouring choice.
Rectangle {
    id: seg
    property var options: []          // [{ value, text, glyph }] - glyph (a Theme.glyph key) is optional
    property string current: ""
    property bool compact: false      // 28 px tall instead of Theme.controlHeight
    property int segmentWidth: 0      // fixed width per segment; 0 = fit each label
    signal picked(string value)

    readonly property int inset: 3
    readonly property int currentIndex: options.findIndex(o => o.value === current)

    function pickAt(i) {
        if (i < 0 || i >= options.length) return
        if (options[i].value !== current) picked(options[i].value)
    }

    implicitWidth: row.implicitWidth + 2 * inset
    implicitHeight: compact ? 28 : Theme.controlHeight
    radius: Theme.radiusControl + 2
    color: Theme.hover
    border.width: 1
    border.color: Theme.border
    opacity: enabled ? 1 : 0.5

    activeFocusOnTab: true
    Keys.onLeftPressed: pickAt(currentIndex - 1)
    Keys.onRightPressed: pickAt(currentIndex + 1)
    Keys.onPressed: event => {
        if (event.key === Qt.Key_Home) { pickAt(0); event.accepted = true }
        else if (event.key === Qt.Key_End) { pickAt(options.length - 1); event.accepted = true }
    }
    Accessible.role: Accessible.Grouping

    Row {
        id: row
        x: seg.inset
        y: seg.inset
        height: seg.height - 2 * seg.inset
        spacing: 3

        Repeater {
            model: seg.options
            delegate: Rectangle {
                id: s
                required property var modelData
                required property int index
                readonly property bool on: seg.current === modelData.value
                readonly property bool hasGlyph: !!modelData.glyph
                readonly property color ink: on ? Theme.textOnAccent : seg.enabled ? Theme.text : Theme.text3  // the control's opacity already says "disabled"
                height: row.height
                // sized for the bold label, so picking a segment never makes the row jump
                readonly property real labelW: Math.ceil(bold.advanceWidth)
                width: seg.segmentWidth > 0 ? seg.segmentWidth : labelW + (hasGlyph ? icon.implicitWidth + 6 : 0) + (seg.compact ? 20 : 24)
                radius: Theme.radiusControl
                color: on ? (mouse.pressed ? Qt.darker(Theme.accentFill, 1.15) : Theme.accentFill)
                          : mouse.pressed ? Theme.border : mouse.containsMouse ? Theme.hover : "transparent"
                Behavior on color { enabled: mouse.containsMouse || mouse.pressed; ColorAnimation { duration: Theme.fast } }  // not on theme switches

                // glyph + label centred as a group, on whole pixels
                Item {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 8, (s.hasGlyph ? icon.implicitWidth + 6 : 0) + Math.ceil(label.implicitWidth))
                    height: parent.height
                    Icon {
                        id: icon
                        visible: s.hasGlyph
                        name: s.modelData.glyph || ""
                        size: seg.compact ? 12 : 14
                        color: s.ink
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Text {
                        id: label
                        x: s.hasGlyph ? icon.implicitWidth + 6 : 0
                        width: parent.width - x
                        anchors.verticalCenter: parent.verticalCenter
                        text: s.modelData.text
                        color: s.ink
                        font.family: Theme.fontFamily
                        font.pixelSize: seg.compact ? Theme.caption : Theme.body
                        font.weight: s.on ? Font.DemiBold : Font.Normal
                        elide: Text.ElideRight
                    }
                }
                TextMetrics { id: bold; text: s.modelData.text; font.family: label.font.family; font.pixelSize: label.font.pixelSize; font.weight: Font.DemiBold }
                MouseArea {
                    id: mouse
                    anchors.fill: parent
                    hoverEnabled: true
                    enabled: seg.enabled
                    onClicked: { seg.forceActiveFocus(Qt.MouseFocusReason); seg.pickAt(s.index) }
                }
                Accessible.role: Accessible.RadioButton
                Accessible.name: modelData.text
                Accessible.checked: on
                Accessible.checkable: true
            }
        }
    }
}
