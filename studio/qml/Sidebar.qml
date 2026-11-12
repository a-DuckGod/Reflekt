import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Reflekt.Ui

// Left column: scene list (open / rename / duplicate / export / delete) and tools.
GlassPanel {
    id: side
    property string filter: ""
    property string renaming: ""

    FileDialog {
        id: importDialog
        title: qsTr("Import a scene")
        nameFilters: [qsTr("Reflekt scenes (*.json *.reflekt-scene)"), qsTr("All files (*)")]
        onAccepted: studio.importScene(selectedFile)
    }
    FileDialog {
        id: exportDialog
        property string sceneId
        title: qsTr("Export scene")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("Reflekt scene (*.json)")]
        onAccepted: studio.exportScene(sceneId, selectedFile)
    }
    Dialog {
        id: confirmDelete
        property string sceneId
        property string sceneName
        anchors.centerIn: Overlay.overlay
        modal: true
        width: 420  // fixed: a wrapping label with an implicit width loops when the text changes language
        title: qsTr("Delete scene")
        standardButtons: Dialog.Cancel | Dialog.Ok
        Label { text: qsTr("Move \"%1\" to the Recycle Bin? Exports already queued in Media Encoder keep their own copy.").arg(confirmDelete.sceneName); wrapMode: Text.Wrap; width: confirmDelete.availableWidth }
        onAccepted: studio.deleteScene(sceneId)
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.s3
        spacing: Theme.s2

        RowLayout {
            Layout.fillWidth: true
            Layout.bottomMargin: Theme.s2
            Rectangle { width: 22; height: 22; radius: 6; color: Theme.accent
                Text { anchors.centerIn: parent; text: "R"; color: Theme.textOnAccent; font.weight: Font.Bold } }
            Text { text: "Reflekt Studio"; color: Theme.text; font.pixelSize: 16; font.family: Theme.fontDisplay; font.weight: Font.DemiBold; Layout.fillWidth: true }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.s2
            PillButton {
                kind: "primary"
                text: qsTr("New scene")
                Layout.fillWidth: true
                onClicked: newMenu.open()
                Menu {
                    id: newMenu
                    y: parent.height + 4
                    MenuItem { text: qsTr("Quick (plain-language settings)"); onTriggered: studio.newScene("quick") }
                    MenuItem { text: qsTr("Simple: one video + one audio path"); onTriggered: studio.newScene("simple") }
                    MenuItem { text: qsTr("With filters"); onTriggered: studio.newScene("filters") }
                    MenuItem { text: qsTr("Blank"); onTriggered: studio.newScene("blank") }
                    MenuSeparator { }
                    MenuItem { text: qsTr("Import from file…"); onTriggered: importDialog.open() }
                }
            }
        }

        Field {
            Layout.fillWidth: true
            placeholderText: qsTr("Search scenes")
            onTextChanged: side.filter = text.toLowerCase()
            Accessible.name: qsTr("Search scenes")
        }

        SectionHeader { text: qsTr("Scenes") + "  " + studio.scenes.length }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 2
            model: studio.scenes.filter(s => side.filter === "" || s.name.toLowerCase().indexOf(side.filter) >= 0)
            ScrollBar.vertical: ScrollBar { }
            delegate: ItemDelegate {
                id: row
                required property var modelData
                width: ListView.view.width
                height: Math.max(34, implicitHeight)  // the rename field is taller than a plain row
                readonly property bool isOpen: !!studio.current && studio.current.sceneId === modelData.id
                background: Rectangle {
                    radius: Theme.radiusControl
                    color: row.isOpen ? Theme.accentSoft : row.hovered ? Theme.hover : "transparent"
                    Behavior on color { ColorAnimation { duration: Theme.fast } }
                }
                contentItem: RowLayout {
                    spacing: Theme.s2
                    Text {
                        visible: side.renaming !== row.modelData.id
                        Layout.fillWidth: true
                        text: row.modelData.name
                        elide: Text.ElideRight
                        color: row.isOpen ? Theme.accentText : Theme.text
                        font.weight: row.isOpen ? Font.DemiBold : Font.Normal
                    }
                    Field {
                        id: renameField
                        visible: side.renaming === row.modelData.id
                        Layout.fillWidth: true
                        text: row.modelData.name
                        function begin() { forceActiveFocus(); selectAll() }
                        onVisibleChanged: if (visible) begin()
                        Component.onCompleted: if (visible) begin()  // row rebuilt while renaming
                        // Enter, or clicking anywhere else, keeps the new name; Escape closes
                        // the field first, so nothing is saved.
                        onEditingFinished: {
                            if (side.renaming !== row.modelData.id) return
                            side.renaming = ""
                            const name = text.trim()
                            if (name !== "" && name !== row.modelData.name) studio.renameScene(row.modelData.id, name)
                        }
                        Keys.onEscapePressed: side.renaming = ""
                    }
                    Text { text: "r" + row.modelData.revision; color: row.isOpen ? Theme.text2 : Theme.text3; font.pixelSize: 11 }
                }
                onClicked: { forceActiveFocus(); studio.openScene(modelData.id) }  // focus first: an open rename field finishes
                onDoubleClicked: side.renaming = modelData.id
                TapHandler { acceptedButtons: Qt.RightButton; onTapped: ctx.popup() }
                Menu {
                    id: ctx
                    MenuItem { text: qsTr("Open"); onTriggered: studio.openScene(row.modelData.id) }
                    MenuItem { text: qsTr("Rename"); onTriggered: side.renaming = row.modelData.id }
                    MenuItem { text: qsTr("Duplicate"); onTriggered: studio.duplicateScene(row.modelData.id) }
                    MenuItem { text: qsTr("Export…"); onTriggered: { exportDialog.sceneId = row.modelData.id; exportDialog.open() } }
                    MenuItem { text: qsTr("Compare with…"); onTriggered: { studio.page = "diff" } }
                    MenuSeparator { }
                    MenuItem { text: qsTr("Delete…"); onTriggered: { confirmDelete.sceneId = row.modelData.id; confirmDelete.sceneName = row.modelData.name; confirmDelete.open() } }
                }
                Accessible.name: modelData.name
            }
            Text {
                anchors.centerIn: parent
                visible: list.count === 0
                text: studio.scenes.length === 0 ? qsTr("No scenes yet") : qsTr("No match")
                color: Theme.text3
            }
        }

        SectionHeader { text: qsTr("Tools") }
        Repeater {
            model: [
                { page: "library", label: qsTr("Preset library") },
                { page: "test", label: qsTr("Scene Test") },
                { page: "diff", label: qsTr("Compare scenes") },
                { page: "settings", label: qsTr("Settings") }
            ]
            delegate: ItemDelegate {
                required property var modelData
                Layout.fillWidth: true
                height: 32
                text: modelData.label
                readonly property bool active: studio.page === modelData.page
                onClicked: studio.page = modelData.page
                background: Rectangle {
                    radius: Theme.radiusControl
                    color: parent.active ? Theme.accentSoft : parent.hovered ? Theme.hover : "transparent"
                    Behavior on color { ColorAnimation { duration: Theme.fast } }
                }
                contentItem: Text { text: parent.text; color: parent.active ? Theme.accentText : Theme.text; font.weight: parent.active ? Font.DemiBold : Font.Normal; verticalAlignment: Text.AlignVCenter }
            }
        }
    }
}
