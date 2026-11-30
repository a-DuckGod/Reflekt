import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// Right-click palette: every detected input, filter, encoder, muxer and output, searchable.
Popup {
    id: pal
    property real worldX: 0
    property real worldY: 0
    signal pick(string type, var data)
    width: 340
    height: 420
    padding: Theme.s2
    modal: false
    focus: true
    background: Rectangle { radius: Theme.radiusCard; color: Theme.surfaceRaised; border.width: 1; border.color: Theme.borderStrong }

    readonly property var items: {
        let out = [
            { group: qsTr("Inputs"), title: qsTr("Video input"), detail: qsTr("Frames from the host"), type: "input.video", data: {} },
            { group: qsTr("Inputs"), title: qsTr("Audio input"), detail: qsTr("Sequence mix or a host track"), type: "input.audio", data: { tracks: "mix" } },
            { group: qsTr("Outputs"), title: qsTr("File output"), detail: "{host_path}", type: "output.file", data: { filename: "{host_path}" } },
            { group: qsTr("Outputs"), title: qsTr("Network output"), detail: "rtmp:// srt:// udp://", type: "output.network", data: { url: "srt://127.0.0.1:9000" } },
            { group: qsTr("Outputs"), title: qsTr("Post-process"), detail: qsTr("Command after export"), type: "postprocess", data: { command: "" } }
        ]
        for (const e of studio.encoders)
            out.push({ group: e.media === "video" ? qsTr("Video encoders") : qsTr("Audio encoders"), title: e.name,
                       detail: (e.usable ? "" : "✖ ") + e.longName + (e.experimental ? " · experimental" : ""),
                       type: "encoder", data: { encoder: e.name, media: e.media }, usable: e.usable })
        for (const f of studio.filters)
            out.push({ group: f.media === "video" ? qsTr("Video filters") : qsTr("Audio filters"), title: f.name, detail: f.description,
                       type: "filter", data: { filter: f.name, media: f.media } })
        for (const m of studio.muxers)
            out.push({ group: qsTr("Containers"), title: m.name, detail: m.longName, type: "muxer", data: { format: m.name } })
        return out
    }
    readonly property var shown: {
        const q = search.text.toLowerCase().trim()
        if (q === "") return items.filter(i => i.type !== "encoder" || i.usable !== false).slice(0, 60)
        // Rank: exact name, name prefix, name contains, then description/group only.
        const rank = i => {
            const t = i.title.toLowerCase()
            if (t === q) return 0
            if (t.startsWith(q)) return 1
            if (t.indexOf(q) >= 0) return 2
            return (i.detail + " " + i.group).toLowerCase().indexOf(q) >= 0 ? 3 : -1
        }
        return items.map(i => ({ i: i, r: rank(i) })).filter(x => x.r >= 0)
                    .sort((a, b) => a.r - b.r || (a.i.usable === false) - (b.i.usable === false) || a.i.title.length - b.i.title.length)
                    .map(x => x.i).slice(0, 200)
    }

    onOpened: { search.text = ""; search.forceActiveFocus(); listView.currentIndex = 0 }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.s2
        Field {
            id: search
            Layout.fillWidth: true
            placeholderText: qsTr("Search filters, encoders, containers…")
            Accessible.name: qsTr("Search nodes")
            Keys.onDownPressed: listView.incrementCurrentIndex()
            Keys.onUpPressed: listView.decrementCurrentIndex()
            onAccepted: if (listView.currentIndex >= 0 && pal.shown.length) { const it = pal.shown[listView.currentIndex]; pal.pick(it.type, it.data); pal.close() }
        }
        ListView {
            id: listView
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: pal.shown
            highlightMoveDuration: 0
            ScrollBar.vertical: ScrollBar { }

            delegate: ItemDelegate {
                required property var modelData
                required property int index
                width: ListView.view.width
                height: 40
                highlighted: ListView.isCurrentItem
                onClicked: { pal.pick(modelData.type, modelData.data); pal.close() }
                background: Rectangle { radius: Theme.radiusControl; color: parent.highlighted ? Theme.accentSoft : parent.hovered ? Theme.hover : "transparent" }
                contentItem: Column {
                    Item {
                        width: parent.width; height: 18
                        Text { text: modelData.title; color: modelData.usable === false ? Theme.text3 : Theme.text; font.weight: Font.DemiBold; elide: Text.ElideRight; width: parent.width - groupText.width - 8 }
                        Text { id: groupText; anchors.right: parent.right; text: modelData.group; color: Theme.text3; font.pixelSize: Theme.caption }
                    }
                    Text { text: modelData.detail || ""; color: Theme.text2; font.pixelSize: Theme.caption; elide: Text.ElideRight; width: parent.width }
                }
            }
        }
    }
}
