import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// Our own title bar (the window has no Windows frame), in the spirit of Discord's: it sits on
// the window's backdrop like the rest of the chrome. Sidebar toggle, mark and name on the left,
// the command search in the middle, the Update button (while one waits) and minimise / maximise /
// close on the right.
// Drag anywhere empty to move (Aero snap included), double-click to maximise.
Item {
    id: bar
    required property var window
    property bool sidebarCollapsed: false
    property var u: null  // the Updater
    signal toggleSidebar()
    signal openPalette()
    implicitHeight: 40

    readonly property bool maxed: window.visibility === Window.Maximized
    readonly property color ink: window.active ? Theme.text : Theme.text3

    function toggleMax() {
        if (bar.maxed) window.showNormal()
        else window.showMaximized()
    }

    // Empty space: move and maximise. Declared first, so every control below sits on top of it.
    Item {
        anchors.fill: parent
        DragHandler {
            target: null
            grabPermissions: PointerHandler.CanTakeOverFromAnything
            onActiveChanged: if (active) bar.window.startSystemMove()
        }
        TapHandler {
            acceptedButtons: Qt.LeftButton
            onDoubleTapped: bar.toggleMax()
        }
    }

    // ---- left: sidebar toggle, mark, name ----
    Row {
        id: left
        anchors { left: parent.left; leftMargin: Theme.gap; verticalCenter: parent.verticalCenter }
        spacing: 6
        ToolButton {
            id: toggle
            width: 36; height: 30
            anchors.verticalCenter: parent.verticalCenter
            onClicked: bar.toggleSidebar()
            Accessible.name: bar.sidebarCollapsed ? qsTr("Expand the sidebar") : qsTr("Collapse the sidebar")
            ToolTip.visible: hovered
            ToolTip.delay: 600
            ToolTip.text: Accessible.name + " (Ctrl+B)"
            background: Rectangle { radius: Theme.radiusControl; color: toggle.down ? Theme.border : toggle.hovered ? Theme.hover : "transparent" }
            contentItem: Icon { name: "menu"; size: 14; color: bar.ink }
        }
        AppLogo { size: 22; anchors.verticalCenter: parent.verticalCenter }
        Text {  // the same mark and name sizes as Transcode's title bar
            anchors.verticalCenter: parent.verticalCenter
            leftPadding: 6
            text: "Reflekt Studio"
            color: bar.ink
            font.family: Theme.fontDisplay
            font.pixelSize: 15
            font.weight: Font.DemiBold
        }
    }

    // ---- middle: the command search (Ctrl+K) ----
    Rectangle {
        id: search
        readonly property real rightEdge: updateButton.visible ? updateButton.x : buttons.x
        readonly property real room: rightEdge - (left.x + left.width) - 2 * Theme.s4
        visible: room >= 180
        width: Math.min(440, room)
        height: 28
        // Centred on the window; slides right only when the left group would touch it.
        x: Math.max(left.x + left.width + Theme.s4, Math.min((bar.width - width) / 2, rightEdge - Theme.s4 - width))
        anchors.verticalCenter: parent.verticalCenter
        radius: Theme.radiusControl
        color: searchMouse.containsMouse ? Theme.surfaceSolid : Theme.surface
        border.width: 1
        border.color: searchMouse.containsMouse ? Theme.borderStrong : Theme.border
        Behavior on color { enabled: searchMouse.containsMouse; ColorAnimation { duration: Theme.fast } }
        Icon { id: searchIcon; name: "search"; size: 12; color: Theme.text2; anchors { left: parent.left; leftMargin: 10; verticalCenter: parent.verticalCenter } }
        Text {
            anchors { left: searchIcon.right; leftMargin: 8; right: keycap.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
            text: qsTr("Search scenes and commands")
            elide: Text.ElideRight
            color: Theme.text2
            font.pixelSize: Theme.caption
        }
        Rectangle {
            id: keycap
            anchors { right: parent.right; rightMargin: 6; verticalCenter: parent.verticalCenter }
            width: keyText.implicitWidth + 10; height: 18
            radius: 4
            color: "transparent"
            border.width: 1
            border.color: Theme.border
            Text { id: keyText; anchors.centerIn: parent; text: "Ctrl K"; color: Theme.text3; font.pixelSize: Theme.caption }
        }
        MouseArea {
            id: searchMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: bar.openPalette()
        }
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Search scenes and commands (Ctrl+K)")
    }

    // ---- right: the Update button while an update waits ----
    UpdateButton {
        id: updateButton
        u: bar.u
        anchors { right: buttons.left; rightMargin: Theme.s2; verticalCenter: parent.verticalCenter }
    }

    // ---- right: caption buttons, drawn like Windows 11's own ----
    CaptionButtons {
        id: buttons
        window: bar.window
        ink: bar.ink
        anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
    }
}
