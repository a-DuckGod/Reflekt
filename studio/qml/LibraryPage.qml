import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// Built-in presets. "Use" copies one into your scenes (with a new id) and opens it.
Item {
    id: page
    property string category: ""
    property string query: ""

    readonly property var categories: {
        const seen = []
        for (const s of studio.library) if (s.category && seen.indexOf(s.category) < 0) seen.push(s.category)
        return seen
    }
    readonly property var shown: studio.library.filter(s =>
        (category === "" || s.category === category) &&
        (query === "" || (s.name + " " + s.description + " " + s.tags.join(" ")).toLowerCase().indexOf(query.toLowerCase()) >= 0))

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.s4
        spacing: Theme.s3

        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Preset library"); color: Theme.text; font.pixelSize: Theme.title; font.family: Theme.fontDisplay; font.weight: Font.DemiBold; Layout.fillWidth: true }
            Field { Layout.preferredWidth: 260; placeholderText: qsTr("Search presets…"); onTextChanged: page.query = text; Accessible.name: qsTr("Search presets") }
        }
        Flow {
            Layout.fillWidth: true
            spacing: 6
            PillButton { compact: true; kind: page.category === "" ? "primary" : "secondary"; text: qsTr("All"); onClicked: page.category = "" }
            Repeater {
                model: page.categories
                delegate: PillButton {
                    required property string modelData
                    compact: true
                    kind: page.category === modelData ? "primary" : "secondary"
                    text: studio.platformNames[modelData] || modelData
                    onClicked: page.category = modelData
                }
            }
        }

        GridView {
            id: grid
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            readonly property int cols: Math.max(1, Math.floor(width / 330))
            cellWidth: width / cols
            cellHeight: 190
            model: page.shown
            ScrollBar.vertical: ScrollBar { }
            keyNavigationEnabled: true
            Accessible.role: Accessible.List
            Accessible.name: qsTr("Presets")
            delegate: Item {
                required property var modelData
                width: grid.cellWidth
                height: grid.cellHeight
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: Theme.s1 + 2
                    radius: Theme.radiusCard
                    color: Theme.surfaceSolid
                    border.width: 1
                    border.color: hov.hovered ? Theme.borderStrong : Theme.border
                    HoverHandler { id: hov }
                    ToolTip.visible: hov.hovered && modelData.description !== ""
                    ToolTip.delay: 600
                    ToolTip.text: modelData.description
                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: Theme.s3
                        spacing: Theme.s1
                        Text { Layout.fillWidth: true; text: modelData.name; color: Theme.text; font.weight: Font.DemiBold; elide: Text.ElideRight }
                        Text { Layout.fillWidth: true; text: modelData.summary; color: Theme.text2; font.pixelSize: Theme.caption; elide: Text.ElideRight }
                        Text { Layout.fillWidth: true; Layout.fillHeight: true; text: modelData.description; color: Theme.text2; font.pixelSize: Theme.caption; wrapMode: Text.Wrap; elide: Text.ElideRight; maximumLineCount: 3 }
                        Flow {
                            Layout.fillWidth: true
                            spacing: 4
                            Repeater { model: modelData.tags.slice(0, 4); delegate: Chip { required property string modelData; text: modelData } }
                            Chip { visible: modelData.missing.length > 0; icon: "warning"; text: qsTr("needs %1").arg(modelData.missing.join(", ")); tone: Theme.warn; filled: true }
                            // A graphics-card preset this PC runs with another encoder (same codec and file type).
                            Chip { visible: modelData.fallbacks.length > 0; icon: "info"; text: qsTr("uses %1 here").arg(modelData.fallbacks.join(", ")) }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Item { Layout.fillWidth: true }
                            PillButton { compact: true; kind: "primary"; text: qsTr("Use"); onClicked: studio.useLibraryScene(modelData.id); Accessible.name: qsTr("Use %1").arg(modelData.name) }
                        }
                    }
                }
            }
        }
        Text { visible: page.shown.length === 0; color: Theme.text3; text: qsTr("No presets match.") }
    }
}
