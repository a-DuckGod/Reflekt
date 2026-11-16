import QtQuick

// The app mark (assets/logo.svg), rasterised at the display's own scale so its curves stay smooth.
Image {
    property int size: 20
    width: size
    height: size
    source: "../assets/logo.svg"  // qml/ and assets/ sit side by side in the module
    sourceSize: Qt.size(size * Screen.devicePixelRatio, size * Screen.devicePixelRatio)
    smooth: true
    mipmap: true
    fillMode: Image.PreserveAspectFit
    Accessible.ignored: true
}
