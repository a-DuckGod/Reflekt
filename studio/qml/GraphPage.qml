import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import Reflekt.Ui

// Advanced mode: the scene as a node graph. Pan with the empty canvas (or middle
// mouse), zoom with the wheel, drag nodes (snapped to an 8-px grid), drag from an
// output pin to connect, right-click for the node palette, Delete removes.
Item {
    id: page
    clip: true
    property var doc
    property string selected: ""
    signal select(string id)

    property real zoom: 1
    property real panX: 60
    property real panY: 60
    property bool snap: true
    property var livePos: ({})            // id -> {x, y} while a node is dragged
    property string connectFrom: ""
    property point connectPoint: Qt.point(0, 0)
    property string hoverTarget: ""
    property string hoverReason: ""
    readonly property var nodes: doc ? doc.nodes : []
    readonly property var nodeMap: {
        const m = {}
        for (const n of nodes) m[n.id] = n
        return m
    }
    readonly property var links: doc ? doc.links : []

    readonly property int nodeW: 212
    function nodeH(n) { return 62 + Math.max(0, (n.inputs || []).length - 1) * 20 }
    function nodeById(id) { return nodeMap[id] || null }
    function posOf(n) { return livePos[n.id] || { x: n.x, y: n.y } }
    function toScreen(wx, wy) { return Qt.point(wx * zoom + panX, wy * zoom + panY) }
    function toWorld(sx, sy) { return Qt.point((sx - panX) / zoom, (sy - panY) / zoom) }
    function snapped(v) { return snap ? Math.round(v / 8) * 8 : v }
    function nodeAt(wx, wy) {
        for (let i = nodes.length - 1; i >= 0; --i) {
            const n = nodes[i], p = posOf(n)
            if (wx >= p.x - 10 && wx <= p.x + nodeW + 10 && wy >= p.y && wy <= p.y + nodeH(n)) return n.id
        }
        return ""
    }
    function endConnect() {               // drop the dashed drag wire
        connectFrom = ""
        hoverTarget = ""
        hoverReason = ""
    }
    function zoomAt(factor, sx, sy) {
        const w = toWorld(sx, sy)
        zoom = Math.max(0.3, Math.min(2.5, zoom * factor))
        panX = sx - w.x * zoom
        panY = sy - w.y * zoom
    }
    property string fittedFor: ""          // doc id the view was last fitted to
    function fitIfNew() { if (doc && visible && width > 0 && height > 0 && fittedFor !== doc.sceneId) fit() }
    function fit() {
        if (!nodes.length || width <= 0 || height <= 0) return
        fittedFor = doc ? doc.sceneId : ""
        let x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9
        for (const n of nodes) { x0 = Math.min(x0, n.x); y0 = Math.min(y0, n.y); x1 = Math.max(x1, n.x + nodeW); y1 = Math.max(y1, n.y + nodeH(n)) }
        const w = x1 - x0 + 120, h = y1 - y0 + 120
        zoom = Math.max(0.3, Math.min(1.4, Math.min(width / w, (height - 60) / h)))
        panX = (width - (x1 - x0) * zoom) / 2 - x0 * zoom
        panY = (height - (y1 - y0) * zoom) / 2 - y0 * zoom
    }
    onDocChanged: if (doc && visible && width > 0 && height > 0 && fittedFor !== doc.sceneId) Qt.callLater(fitIfNew)
    onVisibleChanged: if (doc && visible && width > 0 && height > 0 && fittedFor !== doc.sceneId) Qt.callLater(fitIfNew)
    onWidthChanged: if (doc && visible && width > 0 && height > 0 && fittedFor !== doc.sceneId) Qt.callLater(fitIfNew)
    onHeightChanged: if (doc && visible && width > 0 && height > 0 && fittedFor !== doc.sceneId) Qt.callLater(fitIfNew)

    Rectangle { anchors.fill: parent; color: Theme.canvas; visible: !Theme.translucent }  // in glass mode the page sheet is the canvas

    // dot grid: one dot, drawn once per zoom level and tiled by the GPU; panning and
    // resizing only move or stretch the tiled rectangle. (It was a Canvas whose script drew
    // every dot, about 5,000 calls and a full-size texture upload, on each pan and resize step.)
    Item {
        id: grid
        anchors.fill: parent
        clip: true
        readonly property real step: 16 * page.zoom
        readonly property int tile: 32
        visible: step >= 6
        Image {
            readonly property real k: grid.step / grid.tile
            x: ((page.panX % grid.step) + grid.step) % grid.step - grid.step
            y: ((page.panY % grid.step) + grid.step) % grid.step - grid.step
            width: (grid.width + 2 * grid.step) / k
            height: (grid.height + 2 * grid.step) / k
            scale: k
            transformOrigin: Item.TopLeft
            fillMode: Image.Tile
            horizontalAlignment: Image.AlignLeft
            verticalAlignment: Image.AlignTop
            smooth: true
            cache: true
            sourceSize: Qt.size(grid.tile, grid.tile)
            source: "data:image/svg+xml," + encodeURIComponent("<svg xmlns='http://www.w3.org/2000/svg' width='32' height='32'><rect width='3' height='3' fill='" + (Theme.dark ? "white" : "black") + "' fill-opacity='" + (Theme.dark ? "0.08" : "0.09") + "'/></svg>")
        }
    }

    // background: pan, zoom, deselect, palette
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
        property point last
        cursorShape: pressed && pressedButtons & (Qt.LeftButton | Qt.MiddleButton) ? Qt.ClosedHandCursor : Qt.ArrowCursor
        onPressed: mouse => {
            last = Qt.point(mouse.x, mouse.y)
            page.forceActiveFocus()
            if (mouse.button === Qt.LeftButton) page.select("")
        }
        onPositionChanged: mouse => {
            if (!(pressedButtons & (Qt.LeftButton | Qt.MiddleButton))) return
            page.panX += mouse.x - last.x
            page.panY += mouse.y - last.y
            last = Qt.point(mouse.x, mouse.y)
        }
        onClicked: mouse => {
            if (mouse.button !== Qt.RightButton || !page.doc) return
            const w = page.toWorld(mouse.x, mouse.y)
            palette.worldX = page.snapped(w.x)
            palette.worldY = page.snapped(w.y)
            palette.x = Math.min(mouse.x, page.width - palette.width - 8)
            palette.y = Math.min(mouse.y, page.height - palette.height - 8)
            palette.open()
        }
        onWheel: wheel => page.zoomAt(wheel.angleDelta.y > 0 ? 1.12 : 1 / 1.12, wheel.x, wheel.y)
    }

    // links (screen space, so they stay crisp at any zoom)
    // nodes + wires in world space so pan, zoom, and window resize just transform one Item on GPU
    Item {
        id: world
        x: page.panX
        y: page.panY
        scale: page.zoom
        transformOrigin: Item.TopLeft

        Repeater {
            model: page.links
            delegate: Shape {
                id: linkWire
                required property var modelData
                readonly property var a: page.nodeById(modelData.from)
                readonly property var b: page.nodeById(modelData.to)
                readonly property var pa: a ? page.posOf(a) : ({ x: 0, y: 0 })
                readonly property var pb: b ? page.posOf(b) : ({ x: 0, y: 0 })
                readonly property int pinIdx: b ? Math.max(0, (b.inputs || []).indexOf(modelData.toPin)) : 0
                readonly property real sx: pa.x + page.nodeW
                readonly property real sy: pa.y + 46
                readonly property real ex: pb.x
                readonly property real ey: pb.y + 46 + pinIdx * 20
                // Handle length: half the gap when the wire runs forward, so it never overshoots
                // the pin and hooks back (a fixed 40-px minimum did on close nodes); a loop
                // only for wires that run backward.
                readonly property real dx: ex >= sx ? (ex - sx) * 0.5 : Math.max(40, (sx - ex) * 0.5)
                readonly property bool disabled: !a || !b || !a.enabled || !b.enabled
                visible: !!a && !!b
                preferredRendererType: Shape.CurveRenderer
                ShapePath {
                    fillColor: "transparent"
                    strokeWidth: 2.2
                    capStyle: ShapePath.RoundCap
                    strokeStyle: linkWire.disabled ? ShapePath.DashLine : ShapePath.SolidLine
                    dashPattern: [3, 2.5]
                    strokeColor: linkWire.disabled ? Theme.text3 : Theme.mediaColor(linkWire.modelData.media)
                    startX: linkWire.sx; startY: linkWire.sy
                    PathCubic {
                        control1X: linkWire.sx + linkWire.dx; control1Y: linkWire.sy
                        control2X: linkWire.ex - linkWire.dx; control2Y: linkWire.ey
                        x: linkWire.ex; y: linkWire.ey
                    }
                }
            }
        }

        Shape {
            id: dragWire
            readonly property var a: page.connectFrom !== "" ? page.nodeById(page.connectFrom) : null
            readonly property var pa: a ? page.posOf(a) : ({ x: 0, y: 0 })
            readonly property point ep: page.connectFrom !== "" ? page.toWorld(page.connectPoint.x, page.connectPoint.y) : Qt.point(0, 0)
            readonly property real sx: pa.x + page.nodeW
            readonly property real sy: pa.y + 46
            readonly property real dx: Math.max(40, Math.abs(ep.x - sx) * 0.5)
            readonly property bool ok: page.hoverTarget !== "" && page.hoverReason === ""
            readonly property bool bad: page.hoverTarget !== "" && page.hoverReason !== ""
            visible: !!a
            preferredRendererType: Shape.CurveRenderer
            ShapePath {
                fillColor: "transparent"
                strokeWidth: 2.2
                capStyle: ShapePath.RoundCap
                strokeStyle: ShapePath.DashLine
                dashPattern: [3, 2.5]
                strokeColor: dragWire.bad ? Theme.err : dragWire.ok ? Theme.ok : (dragWire.a ? Theme.mediaColor(dragWire.a.media) : Theme.text3)
                startX: dragWire.sx; startY: dragWire.sy
                PathCubic {
                    control1X: dragWire.sx + dragWire.dx; control1Y: dragWire.sy
                    control2X: dragWire.ep.x - dragWire.dx; control2Y: dragWire.ep.y
                    x: dragWire.ep.x; y: dragWire.ep.y
                }
            }
        }

        Repeater {
            model: page.nodes
            delegate: NodeItem {
                required property var modelData
                node: modelData
                zoom: page.zoom
                x: page.posOf(modelData).x
                y: page.posOf(modelData).y
                selected: page.selected === modelData.id
                hint: page.connectFrom !== "" && page.hoverTarget === modelData.id ? (page.hoverReason === "" ? "ok" : "bad") : ""
                hintText: hint === "bad" ? page.hoverReason : ""
                onPressed: page.select(modelData.id)
                onDragged: (dx, dy) => {
                    const p = page.posOf(modelData)
                    const lp = Object.assign({}, page.livePos)
                    lp[modelData.id] = { x: p.x + dx / page.zoom, y: p.y + dy / page.zoom }
                    page.livePos = lp
                }
                onReleased: {
                    const p = page.livePos[modelData.id]
                    if (p) page.doc.moveNode(modelData.id, page.snapped(p.x), page.snapped(p.y))
                    const lp = Object.assign({}, page.livePos)
                    delete lp[modelData.id]
                    page.livePos = lp
                }
                onOutputPressed: p => { page.connectFrom = modelData.id; page.connectPoint = page.mapFromItem(null, p.x, p.y) }
                onOutputDragged: p => {
                    page.connectPoint = page.mapFromItem(null, p.x, p.y)
                    const w = page.toWorld(page.connectPoint.x, page.connectPoint.y)
                    const t = page.nodeAt(w.x, w.y)
                    page.hoverTarget = t === modelData.id ? "" : t
                    page.hoverReason = page.hoverTarget !== "" ? page.doc.canConnect(modelData.id, page.hoverTarget) : ""
                }
                onOutputReleased: p => {
                    if (page.hoverTarget !== "") {
                        if (page.hoverReason === "") page.doc.connectNodes(modelData.id, page.hoverTarget)
                        else studio.showToast(page.hoverReason)
                    }
                    page.endConnect()
                }
                onOutputCanceled: page.endConnect()
                onInputClicked: pin => page.doc.disconnectInput(modelData.id, pin)
            }
        }
    }

    // keyboard: Delete, arrows (Shift = 32 px), F = fit, +/- zoom
    focus: true
    Keys.onPressed: event => {
        if (!page.doc) return
        if (event.key === Qt.Key_F && !(event.modifiers & Qt.ControlModifier)) { page.fit(); event.accepted = true; return }
        if (event.key === Qt.Key_Plus || event.key === Qt.Key_Equal) { page.zoomAt(1.15, width / 2, height / 2); event.accepted = true; return }
        if (event.key === Qt.Key_Minus) { page.zoomAt(1 / 1.15, width / 2, height / 2); event.accepted = true; return }
        if (page.selected === "") return
        if (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) {
            page.doc.removeNode(page.selected)
            page.select("")
            event.accepted = true
            return
        }
        const n = page.nodeById(page.selected)
        if (!n) return
        const step = event.modifiers & Qt.ShiftModifier ? 32 : 8
        let dx = 0, dy = 0
        if (event.key === Qt.Key_Left) dx = -step
        else if (event.key === Qt.Key_Right) dx = step
        else if (event.key === Qt.Key_Up) dy = -step
        else if (event.key === Qt.Key_Down) dy = step
        else return
        page.doc.moveNode(n.id, n.x + dx, n.y + dy)
        event.accepted = true
    }

    // empty state
    Column {
        anchors.centerIn: parent
        visible: !!page.doc && page.nodes.length === 0
        spacing: Theme.s2
        Text { anchors.horizontalCenter: parent.horizontalCenter; text: qsTr("Empty scene"); color: Theme.text; font.pixelSize: Theme.title; font.weight: Font.DemiBold }
        Text { anchors.horizontalCenter: parent.horizontalCenter; text: qsTr("Right-click anywhere to add inputs, filters, encoders, a container and an output."); color: Theme.text2 }
    }

    // toolbar
    Row {
        anchors.left: parent.left; anchors.top: parent.top; anchors.margins: Theme.s3
        spacing: Theme.s1
        PillButton { compact: true; text: qsTr("Add node…"); onClicked: { palette.worldX = page.snapped(page.toWorld(page.width / 2, page.height / 2).x); palette.worldY = page.snapped(page.toWorld(page.width / 2, page.height / 2).y); palette.x = 12; palette.y = 48; palette.open() } }
        PillButton { compact: true; text: qsTr("Fit"); onClicked: page.fit() }
        PillButton { compact: true; text: "−"; width: 32; onClicked: page.zoomAt(1 / 1.15, page.width / 2, page.height / 2); Accessible.name: qsTr("Zoom out") }
        Rectangle { width: 52; height: 28; radius: Theme.radiusControl; color: Theme.surfaceSolid; border.width: 1; border.color: Theme.border
            Text { anchors.centerIn: parent; text: Math.round(page.zoom * 100) + "%"; color: Theme.text2; font.pixelSize: Theme.caption } }
        PillButton { compact: true; text: "+"; width: 32; onClicked: page.zoomAt(1.15, page.width / 2, page.height / 2); Accessible.name: qsTr("Zoom in") }
        PillButton { compact: true; kind: page.snap ? "primary" : "secondary"; text: qsTr("Snap"); onClicked: page.snap = !page.snap }
    }

    MiniMap {
        anchors.right: parent.right; anchors.bottom: parent.bottom; anchors.margins: Theme.s3
        visible: page.nodes.length > 0
        nodes: page.nodes
        viewX: -page.panX / page.zoom
        viewY: -page.panY / page.zoom
        viewW: page.width / page.zoom
        viewH: page.height / page.zoom
        onNavigate: (wx, wy) => { page.panX = page.width / 2 - wx * page.zoom; page.panY = page.height / 2 - wy * page.zoom }
    }

    NodePalette {
        id: palette
        onPick: (type, data) => {
            const id = page.doc.addNode(type, data, palette.worldX, palette.worldY)
            page.select(id)
        }
    }
}
