import QtQuick

// Minimise, maximise / restore and close, drawn like Windows 11's own, for a window without
// a Windows frame (Studio's and Transcode's title bars). Anchor it to the bar's right, top and
// bottom: the close button's red reaches the window's top-right corner, as in Windows.
Row {
    id: caption
    required property var window
    property color ink: window.active ? Theme.text : Theme.text3
    readonly property bool maxed: window.visibility === Window.Maximized
    function toggleMax() {
        if (caption.maxed) window.showNormal()
        else window.showMaximized()
    }

    Repeater {
        model: ["minimize", "maximize", "close"]
        delegate: Item {
            id: btn
            required property string modelData
            width: 46; height: caption.height
            readonly property bool isClose: modelData === "close"
            Rectangle {
                anchors.fill: parent
                color: btn.isClose ? (m.pressed ? "#B3261A" : m.containsMouse ? "#C42B1C" : "transparent")
                                   : (m.pressed ? Theme.border : m.containsMouse ? Theme.hover : "transparent")
                Behavior on color { enabled: m.containsMouse || m.pressed; ColorAnimation { duration: Theme.fast } }
            }
            Icon {
                anchors.centerIn: parent
                name: btn.modelData === "maximize" && caption.maxed ? "restore" : btn.modelData
                size: 10
                color: btn.isClose && m.containsMouse ? "white" : caption.ink
            }
            MouseArea {
                id: m
                anchors.fill: parent
                hoverEnabled: true
                onClicked: {
                    if (btn.modelData === "minimize") caption.window.showMinimized()
                    else if (btn.modelData === "maximize") caption.toggleMax()
                    else caption.window.close()
                }
            }
            Accessible.role: Accessible.Button
            Accessible.name: btn.modelData === "minimize" ? qsTr("Minimise") : btn.modelData === "maximize" ? (caption.maxed ? qsTr("Restore") : qsTr("Maximise")) : qsTr("Close")
            Accessible.onPressAction: m.clicked(null)
        }
    }
}
