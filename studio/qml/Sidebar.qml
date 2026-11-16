import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Reflekt.Ui

// Left column: scene list (open / rename / duplicate / export / delete) and tools.
// Collapses to a rail of icons (Ctrl+B or the title bar's menu button); the command palette
// (Ctrl+K) reaches every scene from there.
GlassPanel {
    id: side
    property string filter: ""
    property string renaming: ""
    property bool collapsed: false
    signal openPalette()
    clip: true

    function importScene() { importDialog.open() }

    Menu {
        id: newMenu
        MenuItem { text: qsTr("Quick (plain-language settings)"); onTriggered: studio.newScene("quick") }
        MenuItem { text: qsTr("Simple: one video + one audio path"); onTriggered: studio.newScene("simple") }
        MenuItem { text: qsTr("With filters"); onTriggered: studio.newScene("filters") }
        MenuItem { text: qsTr("Blank"); onTriggered: studio.newScene("blank") }
        MenuSeparator { }
        MenuItem { text: qsTr("Import from file…"); onTriggered: importDialog.open() }
    }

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
        anchors.margins: side.collapsed ? Theme.s2 : Theme.s3
        spacing: Theme.s2

        PillButton {
            id: newBtn
            kind: "primary"
            glyph: "add"
            iconOnly: side.collapsed
            text: qsTr("New scene")
            Layout.fillWidth: true
            onClicked: newMenu.popup(newBtn, 0, newBtn.height + 4)
            ToolTip.visible: side.collapsed && hovered
            ToolTip.delay: 300
            ToolTip.text: text
        }

        Field {
            visible: !side.collapsed
            Layout.fillWidth: true
            placeholderText: qsTr("Filter scenes")
            onTextChanged: side.filter = text.toLowerCase()
            Accessible.name: qsTr("Filter scenes")
        }

        // Rail: the scene list does not fit, so its entry opens the palette's scene search.
        RailItem { rail: true; visible: side.collapsed; glyph: "search"; label: qsTr("Search scenes and commands (Ctrl+K)"); onActivated: side.openPalette() }

        SectionHeader { visible: !side.collapsed; text: qsTr("Scenes") + "  " + studio.scenes.length }

        ListView {
            id: list
            visible: !side.collapsed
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

        Item { visible: side.collapsed; Layout.fillHeight: true }  // rail: tools sit at the bottom

        SectionHeader { visible: !side.collapsed; text: qsTr("Tools") }
        Repeater {
            model: [
                { page: "library", glyph: "library", label: qsTr("Preset library") },
                { page: "test", glyph: "play", label: qsTr("Scene Test") },
                { page: "diff", glyph: "compare", label: qsTr("Compare scenes") },
                { page: "settings", glyph: "settings", label: qsTr("Settings") }
            ]
            delegate: RailItem {
                required property var modelData
                rail: side.collapsed
                glyph: modelData.glyph
                label: modelData.label
                active: studio.page === modelData.page
                onActivated: studio.page = modelData.page
            }
        }
    }

    // A tool row: icon and label, or the icon alone (with a tooltip) on the rail.
    component RailItem: ItemDelegate {
        id: item
        property string glyph
        property string label
        property bool active: false
        property bool rail: false
        signal activated()
        Layout.fillWidth: true
        implicitHeight: item.rail ? 40 : 34
        leftPadding: item.rail ? 0 : 10
        rightPadding: item.rail ? 0 : 10
        onClicked: activated()
        Accessible.name: label
        ToolTip.visible: item.rail && hovered
        ToolTip.delay: 300
        ToolTip.text: label
        background: Rectangle {
            radius: Theme.radiusControl
            color: item.active ? Theme.accentSoft : item.hovered ? Theme.hover : "transparent"
            Behavior on color { ColorAnimation { duration: Theme.fast } }
        }
        contentItem: Item {
            Icon {
                id: ic
                name: item.glyph
                size: item.rail ? 16 : 14
                color: item.active ? Theme.accentText : Theme.text2
                x: item.rail ? (parent.width - width) / 2 : 0
                width: 18
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                visible: !item.rail
                anchors { left: ic.right; leftMargin: 10; right: parent.right; verticalCenter: parent.verticalCenter }
                text: item.label
                elide: Text.ElideRight
                color: item.active ? Theme.accentText : Theme.text
                font.weight: item.active ? Font.DemiBold : Font.Normal
            }
        }
    }
}
