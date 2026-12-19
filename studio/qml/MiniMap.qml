import QtQuick
import Reflekt.Ui

// Overview of the whole graph with the visible area; click or drag to move there.
Rectangle {
    id: mm
    property var nodes: []
    property real viewX: 0      // visible world rect
    property real viewY: 0
    property real viewW: 100
    property real viewH: 100
    signal navigate(real worldX, real worldY)  // centre of the new view

    width: 180; height: 112
    radius: Theme.radiusControl
    color: Theme.surfaceSolid
    opacity: 0.94
    border.width: 1
    border.color: Theme.border

    readonly property var bounds: {
        let x0 = viewX, y0 = viewY, x1 = viewX + viewW, y1 = viewY + viewH
        for (const n of nodes) { x0 = Math.min(x0, n.x); y0 = Math.min(y0, n.y); x1 = Math.max(x1, n.x + 212); y1 = Math.max(y1, n.y + 80) }
        return { x: x0 - 40, y: y0 - 40, w: x1 - x0 + 80, h: y1 - y0 + 80 }
    }
    readonly property real k: Math.min((width - 8) / bounds.w, (height - 8) / bounds.h)

    Repeater {
        model: mm.nodes
        delegate: Rectangle {
            required property var modelData
            x: 4 + (modelData.x - mm.bounds.x) * mm.k
            y: 4 + (modelData.y - mm.bounds.y) * mm.k
            width: Math.max(3, 212 * mm.k); height: Math.max(2, 62 * mm.k)
            radius: 2
            color: Theme.mediaColor(modelData.media)
            opacity: 0.7
        }
    }
    Rectangle {
        x: 4 + (mm.viewX - mm.bounds.x) * mm.k
        y: 4 + (mm.viewY - mm.bounds.y) * mm.k
        width: mm.viewW * mm.k; height: mm.viewH * mm.k
        color: "transparent"
        border.width: 1.5
        border.color: Theme.accent
        radius: 2
    }
    MouseArea {
        anchors.fill: parent
        function go(mouse) { if (mm.k > 0) mm.navigate(mm.bounds.x + (mouse.x - 4) / mm.k, mm.bounds.y + (mouse.y - 4) / mm.k) }
        onPressed: mouse => go(mouse)
        onPositionChanged: mouse => go(mouse)
    }
    Accessible.role: Accessible.Graphic
    Accessible.name: qsTr("Graph overview")
}
