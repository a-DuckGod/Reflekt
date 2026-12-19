import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Reflekt.Ui

// Drop files or folders anywhere on the page; each becomes one job.
Item {
    id: page
    function openFiles() { fileDialog.open() }

    FileDialog {
        id: fileDialog
        title: qsTr("Add media files")
        fileMode: FileDialog.OpenFiles
        onAccepted: app.addUrls(selectedFiles)
    }
    FolderDialog {
        id: addFolderDialog
        title: qsTr("Add every media file in a folder")
        onAccepted: app.addUrls([selectedFolder])
    }
    FolderDialog {
        id: outFolderDialog
        title: qsTr("Output folder")
        onAccepted: { const p = app.urlToLocalPath(selectedFolder); if (p !== "") { app.outputFolder = p; app.outputMode = "folder" } }
    }

    DropArea {
        id: drop
        anchors.fill: parent
        keys: ["text/uri-list"]
        onDropped: d => { if (d.hasUrls) { app.addUrls(d.urls); d.acceptProposedAction() } }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.s4
        spacing: Theme.s3

        // ---- defaults for new files ----
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: defaults.implicitHeight + 2 * Theme.s3
            radius: Theme.radiusCard
            color: Theme.surfaceSolid
            border.width: 1
            border.color: Theme.border
            GridLayout {
                id: defaults
                anchors.fill: parent
                anchors.margins: Theme.s3
                columns: 4
                columnSpacing: Theme.s3
                rowSpacing: Theme.s2

                Text { text: qsTr("Scene"); color: Theme.text2 }
                BoundComboBox {
                    id: sceneBox
                    Layout.fillWidth: true
                    model: app.scenes.map(s => s.name)
                    boundIndex: app.scenes.findIndex(s => s.id === app.defaultScene)
                    displayText: app.scenes.length === 0 ? qsTr("No scenes yet: create one in Reflekt Studio") : currentText
                    onActivated: i => app.defaultScene = app.scenes[i].id
                    Accessible.name: qsTr("Scene for new files")
                    ToolTip.visible: hovered && currentIndex >= 0
                    ToolTip.delay: 600
                    ToolTip.text: currentIndex >= 0 ? (app.scenes[currentIndex].description || app.scenes[currentIndex].summary) : ""
                }
                PillButton { compact: true; kind: "ghost"; text: qsTr("Edit in Studio"); enabled: app.defaultScene !== ""; onClicked: app.openInStudio(app.defaultScene) }
                Text { Layout.fillWidth: true; color: Theme.text3; font.pixelSize: Theme.caption; elide: Text.ElideRight
                       text: { const s = app.scenes.find(x => x.id === app.defaultScene); return s ? s.summary : "" } }

                Text { text: qsTr("Save to"); color: Theme.text2 }
                RowLayout {
                    Layout.fillWidth: true
                    BoundComboBox {
                        Layout.preferredWidth: 200
                        model: [qsTr("Next to each source"), qsTr("A folder…")]
                        boundIndex: app.outputMode === "folder" ? 1 : 0
                        onActivated: i => { if (i === 1) { if (app.outputFolder === "") outFolderDialog.open(); else app.outputMode = "folder" } else app.outputMode = "source" }
                        Accessible.name: qsTr("Where outputs go")
                    }
                    Text { visible: app.outputMode === "folder"; Layout.fillWidth: true; text: app.outputFolder; color: Theme.text; elide: Text.ElideMiddle; font.family: Theme.mono; font.pixelSize: 12 }
                    PillButton { visible: app.outputMode === "folder"; compact: true; text: qsTr("Change…"); onClicked: outFolderDialog.open() }
                }
                Text { text: qsTr("Name"); color: Theme.text2 }
                RowLayout {
                    Field {
                        Layout.preferredWidth: 220
                        text: app.namePattern
                        font.family: Theme.mono
                        onEditingFinished: app.namePattern = text
                        Accessible.name: qsTr("File name pattern")
                    }
                    Repeater {
                        model: ["{name}", "{scene}", "{date}", "{time}"]
                        delegate: PillButton { required property string modelData; compact: true; kind: "ghost"; text: modelData; onClicked: app.namePattern = app.namePattern + modelData }
                    }
                    Text { color: Theme.text3; font.pixelSize: Theme.caption; text: "→ " + app.outputPreview(app.defaultScene) }
                }
            }
        }

        // ---- the queue ----
        RowLayout {
            Layout.fillWidth: true
            SectionHeader { text: qsTr("Queue"); first: true }
            Item { Layout.fillWidth: true }
            PillButton { compact: true; text: qsTr("Add files… (Ctrl+O)"); onClicked: fileDialog.open() }
            PillButton { compact: true; text: qsTr("Add folder…"); onClicked: addFolderDialog.open() }
            PillButton { compact: true; kind: "ghost"; text: qsTr("Clear finished"); enabled: app.jobs.done + app.jobs.failed + app.jobs.cancelled > 0; onClicked: app.clearFinished() }
            PillButton { compact: true; kind: "ghost"; text: qsTr("Log folder"); onClicked: app.openLogFolder() }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: Theme.radiusCard
            color: drop.containsDrag ? Theme.accentSoft : Theme.canvas
            border.width: drop.containsDrag ? 2 : 1
            border.color: drop.containsDrag ? Theme.accent : Theme.border

            ListView {
                id: list
                anchors.fill: parent
                anchors.margins: Theme.s2
                clip: true
                spacing: Theme.s2
                model: app.jobs
                ScrollBar.vertical: ScrollBar { }
                Accessible.role: Accessible.List
                Accessible.name: qsTr("Queue")
                delegate: JobRow { width: ListView.view.width }
            }
            Column {
                anchors.centerIn: parent
                visible: list.count === 0
                spacing: Theme.s2
                Text { anchors.horizontalCenter: parent.horizontalCenter; text: qsTr("Drop video or audio files here"); color: Theme.text; font.pixelSize: Theme.title; font.family: Theme.fontDisplay; font.weight: Font.DemiBold }
                Text { anchors.horizontalCenter: parent.horizontalCenter; text: qsTr("Folders work too: every media file inside is added. Each file is encoded with the scene above."); color: Theme.text2 }
                PillButton { anchors.horizontalCenter: parent.horizontalCenter; kind: "primary"; text: qsTr("Add files…"); onClicked: fileDialog.open() }
            }
        }
    }
}
