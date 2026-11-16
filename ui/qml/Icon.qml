import QtQuick

// One glyph from Windows' icon font: `name` is a key of Theme.glyph ("search", "settings"...).
Text {
    property string name: ""
    property int size: 16
    text: Theme.glyph[name] || ""
    font.family: Theme.iconFont
    font.pixelSize: size
    color: Theme.text2
    horizontalAlignment: Text.AlignHCenter
    verticalAlignment: Text.AlignVCenter
    renderType: Text.NativeRendering  // hinted like the system draws its own icons
    Accessible.ignored: true
}
