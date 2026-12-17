import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import QtCore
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
    signal askAssistant()
    clip: true
    // Scene Test and Compare: under "More tools" (open by default with advanced details).
    property bool moreTools: studio.advancedUi
    Settings { category: "sidebar"; property alias moreTools: side.moreTools }

    function importScene() { importDialog.open() }
    function openNewMenu() { newMenu.popup(newBtn, 0, newBtn.height + 4) }
    function closeMenus() { newMenu.dismiss() }

    Menu {
        id: newMenu
        MenuItem { text: qsTr("Describe it to the assistant…"); onTriggered: side.askAssistant() }
        MenuItem { text: qsTr("Guided (recommended)"); onTriggered: studio.newScene("quick") }
        MenuItem { text: qsTr("From a preset…"); onTriggered: studio.page = "library" }
        Menu {
            title: qsTr("Advanced templates")
            MenuItem { text: qsTr("One video + one audio path"); onTriggered: studio.newScene("simple") }
            MenuItem { text: qsTr("With filters"); onTriggered: studio.newScene("filters") }
            MenuItem { text: qsTr("Blank"); onTriggered: studio.newScene("blank") }
        }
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

        RailItem { rail: side.collapsed; glyph: "home"; label: qsTr("Home"); active: studio.page === "home"; onActivated: studio.page = "home" }

        Field {
            visible: !side.collapsed
            Layout.fillWidth: true
            placeholderText: qsTr("Filter scenes")
            onTextChanged: side.filter = text.toLowerCase()
            Accessible.name: qsTr("Filter scenes")
        }

        // Rail: the scene list does not fit, so its entry opens the palette's scene search.
        RailItem { rail: true; visible: side.collapsed; glyph: "search"; label: qsTr("Search scenes and commands (Ctrl+K)"); onActivated: side.openPalette() }

        RowLayout {
            visible: !side.collapsed
            Layout.fillWidth: true
            Layout.topMargin: Theme.s1
            Layout.leftMargin: 10
            Layout.rightMargin: 10
            spacing: Theme.s2
            SectionHeader { text: qsTr("Scenes"); first: true }
            Item { Layout.fillWidth: true }
            Rectangle {
                implicitWidth: countText.implicitWidth + 12
                implicitHeight: 18
                radius: 9
                color: Theme.hover
                Text { id: countText; anchors.centerIn: parent; text: studio.scenes.length; color: Theme.text2; font.pixelSize: Theme.caption }
            }
        }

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
                leftPadding: 10
                rightPadding: 10
                topPadding: 0
                bottomPadding: 0
                readonly property bool isOpen: !!studio.current && studio.current.sceneId === modelData.id && (studio.page === "quick" || studio.page === "graph")
                background: Rectangle {
                    radius: Theme.radiusControl
                    color: row.isOpen ? Theme.accentSoft : row.hovered ? Theme.hover : "transparent"
                    Behavior on color { ColorAnimation { duration: Theme.fast } }
                }
                contentItem: RowLayout {
                    spacing: 10
                    Icon { name: "scene"; size: 14; Layout.preferredWidth: 18; color: row.isOpen ? Theme.accentText : Theme.text3 }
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
                    // how many times it was saved: for experts
                    Text { visible: studio.advancedUi; text: "r" + row.modelData.revision; color: row.isOpen ? Theme.text2 : Theme.text3; font.pixelSize: Theme.caption }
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

        SectionHeader { visible: !side.collapsed; text: qsTr("Tools"); Layout.leftMargin: 10 }
        RailItem { rail: side.collapsed; glyph: "library"; label: qsTr("Preset library"); active: studio.page === "library"; onActivated: studio.page = "library" }
        RailItem { rail: side.collapsed; glyph: "settings"; label: qsTr("Settings"); active: studio.page === "settings"; onActivated: studio.page = "settings" }
        // For testers: checks this PC's encoders and saves a zip to send. Always in view, since
        // the tester checklist says "press Self-test".
        RailItem { rail: side.collapsed; glyph: "checklist"; label: qsTr("Self-test"); active: studio.page === "selftest"; onActivated: studio.page = "selftest" }
        // Testing and comparing: one click away, folded so the list stays short.
        RailItem {
            visible: !side.collapsed
            glyph: "chevronRight"
            glyphRotation: side.moreTools ? 90 : 0
            label: qsTr("More tools")
            muted: true
            onActivated: side.moreTools = !side.moreTools
            Accessible.role: Accessible.Button
            Accessible.description: side.moreTools ? qsTr("Expanded") : qsTr("Collapsed")
        }
        // Slides open and closed. It carries its own gap above (the -s2 margin cancels the
        // layout's spacing), so when closed it takes no room at all.
        Item {
            id: moreBox
            property real reveal: side.collapsed || side.moreTools ? 1 : 0
            Behavior on reveal { NumberAnimation { duration: Theme.medium; easing.type: Easing.OutCubic } }
            Layout.fillWidth: true
            Layout.topMargin: -Theme.s2
            Layout.preferredHeight: Math.round(moreBox.reveal * (Theme.s2 + moreCol.implicitHeight))
            clip: true
            ColumnLayout {
                id: moreCol
                y: Theme.s2 - Math.round((1 - moreBox.reveal) * 8)
                width: parent.width
                spacing: Theme.s2
                opacity: moreBox.reveal
                enabled: moreBox.reveal > 0.5
                RailItem { rail: side.collapsed; indent: !side.collapsed; glyph: "play"; label: qsTr("Scene Test"); active: studio.page === "test"; onActivated: studio.page = "test" }
                RailItem { rail: side.collapsed; indent: !side.collapsed; glyph: "compare"; label: qsTr("Compare scenes"); active: studio.page === "diff"; onActivated: studio.page = "diff" }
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
        property bool muted: false   // a group toggle rather than a destination
        property bool indent: false  // inside a group
        property real glyphRotation: 0
        signal activated()
        Layout.fillWidth: true
        implicitHeight: item.rail ? 40 : 34
        leftPadding: item.rail ? 0 : item.indent ? 22 : 10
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
                rotation: item.glyphRotation
                Behavior on rotation { NumberAnimation { duration: Theme.medium; easing.type: Easing.OutCubic } }
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                visible: !item.rail
                anchors { left: ic.right; leftMargin: 10; right: parent.right; verticalCenter: parent.verticalCenter }
                text: item.label
                elide: Text.ElideRight
                color: item.active ? Theme.accentText : item.muted ? Theme.text2 : Theme.text
                font.weight: item.active ? Font.DemiBold : Font.Normal
            }
        }
    }
}
