import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// Compare two scenes, or two revisions of one scene.
Item {
    id: page
    property string aId: studio.current ? studio.current.sceneId : (studio.scenes.length ? studio.scenes[0].id : "")
    property string bId: aId
    property var aRevs: studio.revisions(aId)
    property var bRevs: studio.revisions(bId)
    property int aRev: aRevs.length > 1 ? aRevs[1].revision : (aRevs.length ? aRevs[0].revision : 0)
    property int bRev: bRevs.length ? bRevs[0].revision : 0
    readonly property var rows: visible && aId !== "" && bId !== "" ? studio.diff(aId, aRev, bId, bRev) : []

    function reloadRevisions() {
        const fallback = studio.current ? studio.current.sceneId : (studio.scenes.length ? studio.scenes[0].id : "")
        if (!studio.scenes.some(s => s.id === aId)) aId = fallback
        if (!studio.scenes.some(s => s.id === bId)) bId = aId
        const newestB = bRevs.length && bRev === bRevs[0].revision  // follow the newest revision if it was selected
        aRevs = aId ? studio.revisions(aId) : []
        bRevs = bId ? studio.revisions(bId) : []
        if (aRevs.length && !aRevs.some(r => r.revision === aRev)) aRev = aRevs.length > 1 ? aRevs[1].revision : aRevs[0].revision
        if (bRevs.length && (newestB || !bRevs.some(r => r.revision === bRev))) bRev = bRevs[0].revision
    }
    onVisibleChanged: if (visible) reloadRevisions()
    Connections { target: studio; function onScenesChanged() { if (page.visible) page.reloadRevisions() } }

    component Picker: ColumnLayout {
        id: pk
        property string title
        property string sceneId
        property var revs
        property int rev
        signal pickScene(string id)
        signal pickRev(int r)
        Layout.fillWidth: true
        spacing: 2
        Text { text: pk.title; color: Theme.text2; font.pixelSize: Theme.caption }
        RowLayout {
            Layout.fillWidth: true
            BoundComboBox {
                Layout.fillWidth: true
                model: studio.scenes.map(s => s.name)
                boundIndex: studio.scenes.findIndex(s => s.id === pk.sceneId)
                onActivated: i => pk.pickScene(studio.scenes[i].id)
                Accessible.name: pk.title + " " + qsTr("scene")
            }
            BoundComboBox {
                Layout.preferredWidth: 170
                model: pk.revs.map(r => r.label)
                boundIndex: Math.max(0, pk.revs.findIndex(r => r.revision === pk.rev))
                onActivated: i => pk.pickRev(pk.revs[i].revision)
                Accessible.name: pk.title + " " + qsTr("revision")
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.s4
        spacing: Theme.s3
        Text { text: qsTr("Compare"); color: Theme.text; font.pixelSize: Theme.title; font.family: Theme.fontDisplay; font.weight: Font.DemiBold }
        Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text2; text: qsTr("Every save keeps the previous revision. Pick two scenes or two revisions to see what changed.") }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.s4
            Picker { title: qsTr("Before (A)"); sceneId: page.aId; revs: page.aRevs; rev: page.aRev
                     onPickScene: id => { page.aId = id; page.aRevs = studio.revisions(id); page.aRev = page.aRevs.length ? page.aRevs[0].revision : 0 }
                     onPickRev: r => page.aRev = r }
            Picker { title: qsTr("After (B)"); sceneId: page.bId; revs: page.bRevs; rev: page.bRev
                     onPickScene: id => { page.bId = id; page.bRevs = studio.revisions(id); page.bRev = page.bRevs.length ? page.bRevs[0].revision : 0 }
                     onPickRev: r => page.bRev = r }
        }
        Text { color: Theme.text2; text: page.rows.length === 0 ? qsTr("No differences.") : qsTr("%n difference(s)", "", page.rows.length) }
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: Theme.radiusCard
            color: Theme.surfaceSolid
            border.width: 1
            border.color: Theme.border
            ListView {
                anchors.fill: parent
                anchors.margins: Theme.s2
                clip: true
                model: page.rows
                spacing: 2
                ScrollBar.vertical: ScrollBar { }
                Accessible.role: Accessible.List
                Accessible.name: qsTr("Differences")
                delegate: Rectangle {
                    required property var modelData
                    readonly property color tone: modelData.kind === "added" ? Theme.ok : modelData.kind === "removed" ? Theme.err : Theme.warn
                    width: ListView.view.width
                    implicitHeight: row.implicitHeight + 10
                    radius: 4
                    color: Qt.rgba(tone.r, tone.g, tone.b, 0.08)
                    RowLayout {
                        id: row
                        anchors.fill: parent
                        anchors.margins: 5
                        spacing: Theme.s2
                        Text { text: modelData.kind === "added" ? "+" : modelData.kind === "removed" ? "−" : "~"; color: parent.parent.tone; font.family: Theme.mono; font.weight: Font.Bold; Layout.alignment: Qt.AlignTop }
                        Text { text: modelData.path; color: Theme.text; font.family: Theme.mono; font.pixelSize: 12; Layout.preferredWidth: 300; Layout.alignment: Qt.AlignTop; wrapMode: Text.WrapAnywhere }
                        Text { Layout.fillWidth: true; visible: modelData.kind !== "added"; text: modelData.before; color: Theme.err; font.family: Theme.mono; font.pixelSize: 12; wrapMode: Text.WrapAnywhere; font.strikeout: modelData.kind === "changed" }
                        Text { Layout.fillWidth: true; visible: modelData.kind !== "removed"; text: modelData.after; color: Theme.ok; font.family: Theme.mono; font.pixelSize: 12; wrapMode: Text.WrapAnywhere }
                    }
                }
            }
        }
    }
}
