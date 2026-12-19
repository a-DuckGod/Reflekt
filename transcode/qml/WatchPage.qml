import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Reflekt.Ui

// Watch folders: files that finish arriving are queued with that folder's scene.
Item {
    id: page
    property string pickingOutputFor: ""

    FolderDialog {
        id: addDialog
        title: qsTr("Folder to watch")
        onAccepted: { const p = app.urlToLocalPath(selectedFolder); if (p !== "") app.watch.add(p) }
    }
    FolderDialog {
        id: outDialog
        title: qsTr("Output folder")
        onAccepted: {
            const p = app.urlToLocalPath(selectedFolder)
            if (p !== "") {
                app.watch.setField(page.pickingOutputFor, "outputFolder", p)
                app.watch.setField(page.pickingOutputFor, "outputMode", "folder")
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.s4
        spacing: Theme.s3

        RowLayout {
            Layout.fillWidth: true
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text { text: qsTr("Watch folders"); color: Theme.text; font.pixelSize: Theme.title; font.family: Theme.fontDisplay; font.weight: Font.DemiBold }
                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: Theme.text2
                    text: qsTr("A file is queued once it has stopped growing for a few seconds and nothing is still writing it. Each file is handled once; Reflekt's own outputs are ignored. Watching starts the queue by itself.")
                }
            }
            PillButton { kind: "primary"; text: qsTr("Add folder…"); onClicked: addDialog.open() }
        }

        ScrollView {
            id: sv
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                width: sv.availableWidth
                spacing: Theme.s2
                Text { visible: app.watch.entries.length === 0; color: Theme.text3; text: qsTr("No folders yet.") }
                Repeater {
                    model: app.watch.entries
                    delegate: Rectangle {
                        id: card
                        required property var modelData
                        Layout.fillWidth: true
                        implicitHeight: g.implicitHeight + 2 * Theme.s3
                        radius: Theme.radiusCard
                        color: Theme.surfaceSolid
                        border.width: 1
                        border.color: Theme.border
                        opacity: modelData.enabled ? 1 : 0.6
                        function set(k, v) { app.watch.setField(modelData.id, k, v) }
                        GridLayout {
                            id: g
                            anchors.fill: parent
                            anchors.margins: Theme.s3
                            columns: 2
                            columnSpacing: Theme.s3
                            rowSpacing: Theme.s2
                            RowLayout {
                                Layout.columnSpan: 2
                                Layout.fillWidth: true
                                ToggleSwitch { checked: card.modelData.enabled; onToggled: card.set("enabled", checked); Accessible.name: qsTr("Watch %1").arg(card.modelData.folder) }
                                Text { Layout.fillWidth: true; text: card.modelData.folder; color: Theme.text; font.weight: Font.DemiBold; elide: Text.ElideMiddle }
                                PillButton { compact: true; kind: "ghost"; text: qsTr("Remove"); onClicked: app.watch.remove(card.modelData.id) }
                            }
                            Text { text: qsTr("Scene"); color: Theme.text2 }
                            BoundComboBox {
                                Layout.fillWidth: true
                                model: [qsTr("Default scene (from the Queue page)")].concat(app.scenes.map(s => s.name))
                                boundIndex: card.modelData.sceneId === "" ? 0 : app.scenes.findIndex(s => s.id === card.modelData.sceneId) + 1
                                onActivated: i => card.set("sceneId", i === 0 ? "" : app.scenes[i - 1].id)
                                Accessible.name: qsTr("Scene")
                            }
                            Text { text: qsTr("Save to"); color: Theme.text2 }
                            RowLayout {
                                Layout.fillWidth: true
                                BoundComboBox {
                                    Layout.preferredWidth: 200
                                    model: [qsTr("Next to each source"), qsTr("A folder…")]
                                    boundIndex: card.modelData.outputMode === "folder" ? 1 : 0
                                    onActivated: i => card.set("outputMode", i === 1 ? "folder" : "source")
                                    Accessible.name: qsTr("Where outputs go")
                                }
                                Text { visible: card.modelData.outputMode === "folder"; Layout.fillWidth: true; text: card.modelData.outputFolder; color: Theme.text; elide: Text.ElideMiddle; font.family: Theme.mono; font.pixelSize: 12 }
                                PillButton { visible: card.modelData.outputMode === "folder"; compact: true; text: qsTr("Change…"); onClicked: { page.pickingOutputFor = card.modelData.id; outDialog.open() } }
                            }
                            Text { text: qsTr("Options"); color: Theme.text2 }
                            RowLayout {
                                spacing: Theme.s2
                                ToggleSwitch { id: subSw; checked: card.modelData.subfolders; onToggled: card.set("subfolders", checked); Accessible.name: subText.text }
                                Text { id: subText; text: qsTr("Include subfolders"); color: Theme.text
                                       TapHandler { onTapped: { subSw.toggle(); subSw.toggled() } } }
                                Item { width: Theme.s4 }
                                ToggleSwitch { id: moveSw; checked: card.modelData.afterSuccess === "move"; onToggled: card.set("afterSuccess", checked ? "move" : "keep"); Accessible.name: moveText.text }
                                Text { id: moveText; text: qsTr("Move finished sources to “Done”"); color: Theme.text
                                       TapHandler { onTapped: { moveSw.toggle(); moveSw.toggled() } } }
                            }
                        }
                    }
                }
            }
        }
    }
}
