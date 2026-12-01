import QtQuick

// Small status pill. Never colour-only: always carries text, and optionally an icon
// (`icon`: a Theme.glyph name, drawn with the system icon font) or a text `glyph`.
Rectangle {
    id: c
    property string text: ""
    property string glyph: ""
    property string icon: ""
    property color tone: Theme.text2
    property bool filled: false
    implicitHeight: 22
    implicitWidth: row.implicitWidth + 16
    radius: height / 2
    color: filled ? Qt.rgba(tone.r, tone.g, tone.b, 0.14) : "transparent"
    border.width: 1
    border.color: Qt.rgba(tone.r, tone.g, tone.b, 0.45)
    Accessible.role: Accessible.StaticText
    Accessible.name: text
    Row {
        id: row
        anchors.centerIn: parent
        spacing: 5
        Icon { visible: c.icon !== ""; name: c.icon; size: 11; color: c.tone; anchors.verticalCenter: parent.verticalCenter }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: (c.glyph ? c.glyph + " " : "") + c.text
            color: c.tone
            font.pixelSize: Theme.caption
            font.family: Theme.fontFamily
            font.weight: Font.DemiBold
        }
    }
}
