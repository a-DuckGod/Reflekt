import QtQuick

Text {
    property bool first: false
    topPadding: first ? 0 : Theme.s3
    bottomPadding: Theme.s1
    color: Theme.text2
    font.pixelSize: Theme.caption
    font.family: Theme.fontFamily
    font.weight: Font.DemiBold
    font.capitalization: Font.AllUppercase
    font.letterSpacing: 0.6
    Accessible.role: Accessible.Heading
}
