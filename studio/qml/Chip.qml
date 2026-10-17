import QtQuick

// Small status pill. Never colour-only: always carries text (and an optional glyph).
Rectangle {
    id: c
    property string text: ""
    property string glyph: ""
    property color tone: Theme.text2
    property bool filled: false
    implicitHeight: 22
    implicitWidth: label.implicitWidth + 16
    radius: height / 2
    color: filled ? Qt.rgba(tone.r, tone.g, tone.b, 0.14) : "transparent"
    border.width: 1
    border.color: Qt.rgba(tone.r, tone.g, tone.b, 0.45)
    Accessible.role: Accessible.StaticText
    Accessible.name: text
    Text {
        id: label
        anchors.centerIn: parent
        text: (c.glyph ? c.glyph + " " : "") + c.text
        color: c.tone
        font.pixelSize: Theme.caption
        font.family: Theme.fontFamily
        font.weight: Font.DemiBold
    }
}
