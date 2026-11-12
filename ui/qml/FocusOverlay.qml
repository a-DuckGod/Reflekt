import QtQuick

// One focus ring for the whole window: follows whatever item has keyboard focus
// while the user navigates with the keyboard (set `active` from the app's input
// tracker). Works for every control, including Basic-style fields that only
// draw a 1-px border of their own.
Item {
    id: overlay
    property Item target: null   // the window's activeFocusItem
    property bool active: false
    anchors.fill: parent
    z: 1000000

    readonly property bool show: active && !!target && target.visible && target.width > 0 && target !== overlay.parent
    property rect box: Qt.rect(0, 0, 0, 0)

    function update() {
        if (!show) return
        // The whole rectangle, not just its corner: an item inside a zoomed view (a graph
        // node at 68%) is smaller on screen than its own width and height say.
        const r = target.mapToItem(overlay, 0, 0, target.width, target.height)
        box = Qt.rect(r.x, r.y, r.width, r.height)
    }
    onTargetChanged: update()
    onShowChanged: update()
    // Items move (scrolling, layout): follow them while visible.
    Timer { interval: 50; repeat: true; running: overlay.show; onTriggered: overlay.update() }

    Rectangle {
        visible: overlay.show
        x: overlay.box.x - 3
        y: overlay.box.y - 3
        width: overlay.box.width + 6
        height: overlay.box.height + 6
        radius: Theme.radiusControl + 3
        color: "transparent"
        border.width: 2
        border.color: Theme.accent
    }
}
