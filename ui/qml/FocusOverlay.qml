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

    // Not around a whole menu or dropdown list: their rows show the keyboard position themselves.
    readonly property bool show: active && !!target && target.visible && target.width > 0 && target !== overlay.parent && !popupList(target)
    function isPopupItem(item) { return String(item).indexOf("QQuickPopupItem") === 0 }
    function popupList(item) {
        if (isPopupItem(item)) return true
        if (item.contentY === undefined || item.currentIndex === undefined) return false  // only a list inside a popup
        for (let p = item.parent; p; p = p.parent)
            if (isPopupItem(p)) return true
        return false
    }
    property rect box: Qt.rect(0, 0, 0, 0)

    function update() {
        if (!show || !target) return  // show can lag a frame behind target: it may just have become null
        // The whole rectangle, not just its corner: an item inside a zoomed view (a graph
        // node at 68%) is smaller on screen than its own width and height say.
        const r = target.mapToItem(overlay, 0, 0, target.width, target.height)
        box = Qt.rect(r.x, r.y, r.width, r.height)
    }
    property Item flickableTarget: null

    function findFlickable(item) {
        let p = item ? item.parent : null
        while (p) {
            if (p.contentX !== undefined && p.contentY !== undefined) return p
            p = p.parent
        }
        return null
    }
    onTargetChanged: {
        flickableTarget = findFlickable(target)
        update()
    }
    onShowChanged: update()
    Connections { target: overlay.target; function onXChanged() { overlay.update() } function onYChanged() { overlay.update() } function onWidthChanged() { overlay.update() } function onHeightChanged() { overlay.update() } }
    Connections { target: overlay.parent; function onWidthChanged() { overlay.update() } function onHeightChanged() { overlay.update() } }
    Connections { target: overlay.flickableTarget; function onContentXChanged() { overlay.update() } function onContentYChanged() { overlay.update() } }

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
