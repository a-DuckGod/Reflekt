import QtQuick
import QtQuick.Controls
import Reflekt.Ui

// One node on the graph. Geometry constants are shared with GraphPage.
Rectangle {
    id: n
    property var node                 // map from SceneDoc.nodes
    property bool selected: false
    property string hint: ""          // "ok" | "bad" while a connection is being dragged over it
    property string hintText: ""
    property real zoom: 1            // the graph's zoom; text detail drops out when zoomed far out
    signal pressed()
    signal dragged(real dx, real dy)
    signal released()
    signal outputPressed(point scenePos)
    signal outputDragged(point scenePos)
    signal outputReleased(point scenePos)
    signal outputCanceled()          // the press was taken away (focus loss, window change)
    signal inputClicked(string pin)

    readonly property int nodeWidth: 212
    readonly property int pinTop: 46
    readonly property int pinStep: 20
    readonly property var inputs: node.inputs || []
    readonly property color mediaColor: Theme.mediaColor(node.media)

    width: nodeWidth
    height: 62 + Math.max(0, inputs.length - 1) * pinStep
    radius: Theme.radiusCard
    color: Theme.surfaceSolid
    opacity: node.enabled ? 1 : 0.5
    border.width: selected ? 2 : hint !== "" ? 2 : 1
    border.color: selected ? Theme.accent : hint === "ok" ? Theme.ok : hint === "bad" ? Theme.err : Theme.border
    activeFocusOnTab: true
    Accessible.role: Accessible.Button
    Accessible.name: node.title + ", " + node.type + (node.status ? ", " + node.status + ": " + node.statusText : "")

    // header with media stripe
    Rectangle {
        id: header
        width: parent.width; height: 30
        radius: Theme.radiusCard
        color: Qt.rgba(n.mediaColor.r, n.mediaColor.g, n.mediaColor.b, Theme.dark ? 0.16 : 0.10)
        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: Theme.radiusCard; color: parent.color }
        Rectangle { width: 4; height: parent.height; radius: 2; color: n.mediaColor }
        Text {
            anchors.left: parent.left; anchors.leftMargin: 14
            anchors.right: badge.left; anchors.rightMargin: 6
            anchors.verticalCenter: parent.verticalCenter
            text: n.node.title || n.node.label
            elide: Text.ElideRight
            // the node is drawn under the graph's scale: hinted native glyphs would be resampled
            // and blur, curve-rendered ones stay sharp at any zoom
            renderType: Text.CurveRendering
            color: Theme.text
            font.weight: Font.DemiBold
            font.pixelSize: 13
        }
        Rectangle {
            id: badge
            anchors.right: parent.right; anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            visible: n.node.status === "error" || n.node.status === "warning"
            width: 18; height: 18; radius: 9
            color: n.node.status === "error" ? Theme.err : Theme.warn
            Text { anchors.centerIn: parent; text: "!"; color: "white"; font.bold: true; font.pixelSize: 12; renderType: Text.CurveRendering }
            ToolTip.visible: badgeMouse.containsMouse
            ToolTip.text: n.node.statusText || ""
            MouseArea { id: badgeMouse; anchors.fill: parent; hoverEnabled: true }
        }
    }
    Text {
        anchors.left: parent.left; anchors.leftMargin: 14
        anchors.right: parent.right; anchors.rightMargin: 14
        y: 36
        // below 50 % this is ~6 px on screen, unreadable with any renderer; the node keeps its height
        visible: n.zoom >= 0.5
        text: n.node.subtitle || n.node.type
        elide: Text.ElideRight
        renderType: Text.CurveRendering
        color: Theme.text2
        font.pixelSize: Theme.caption
    }

    // drag the node body
    MouseArea {
        anchors.fill: parent
        property point last
        cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
        onPressed: mouse => { last = mapToItem(null, mouse.x, mouse.y); n.forceActiveFocus(); n.pressed() }
        onPositionChanged: mouse => {
            const p = mapToItem(null, mouse.x, mouse.y)
            n.dragged(p.x - last.x, p.y - last.y)
            last = p
        }
        onReleased: n.released()
    }

    // input pins (left edge)
    Repeater {
        model: n.inputs
        delegate: Rectangle {
            required property string modelData
            required property int index
            readonly property bool connected: (n.node.connectedInputs || []).indexOf(modelData) >= 0
            x: -7; y: n.pinTop + index * n.pinStep - 7
            width: 14; height: 14; radius: 7
            color: connected ? n.mediaColor : Theme.surfaceSolid
            border.width: 2
            border.color: n.node.type === "muxer" || n.node.type.indexOf("output") === 0 ? Theme.data : n.mediaColor
            ToolTip.visible: pinMouse.containsMouse
            ToolTip.text: connected ? qsTr("%1 – click to disconnect").arg(modelData) : modelData
            MouseArea { id: pinMouse; anchors.fill: parent; anchors.margins: -4; hoverEnabled: true; enabled: parent.connected; onClicked: n.inputClicked(parent.modelData) }
            Accessible.name: qsTr("Input %1").arg(modelData)
        }
    }

    // output pin (right edge)
    Rectangle {
        visible: n.node.hasOutput
        x: n.width - 7; y: n.pinTop - 7
        width: 14; height: 14; radius: 7
        color: outMouse.containsMouse || outMouse.pressed ? n.mediaColor : Theme.surfaceSolid
        border.width: 2
        border.color: n.node.type === "muxer" || n.node.type === "encoder" ? Theme.data : n.mediaColor
        MouseArea {
            id: outMouse
            anchors.fill: parent; anchors.margins: -5
            hoverEnabled: true
            cursorShape: Qt.CrossCursor
            preventStealing: true
            onPressed: mouse => n.outputPressed(mapToItem(null, mouse.x, mouse.y))
            onPositionChanged: mouse => n.outputDragged(mapToItem(null, mouse.x, mouse.y))
            onReleased: mouse => n.outputReleased(mapToItem(null, mouse.x, mouse.y))
            onCanceled: n.outputCanceled()
        }
        Accessible.name: qsTr("Output")
    }

    ToolTip.visible: hint === "bad" && hintText !== ""
    ToolTip.text: hintText
}
