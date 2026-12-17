import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// Ctrl+K: one search box for every scene and every command. Type to filter, arrows to move,
// Enter to run, Escape to close.
Popup {
    id: pal
    property var doc
    signal toggleSidebar()
    signal importScene()
    signal askAssistant(string text)  // go Home and hand the text to the assistant
    signal showWelcome()

    parent: Overlay.overlay
    x: Math.round((parent.width - width) / 2)
    y: 64
    width: Math.min(600, parent.width - 48)
    height: Math.min(contentCol.implicitHeight + 2 * padding, parent.height - 120)
    padding: 8
    modal: true
    focus: true
    dim: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    Overlay.modal: Rectangle { color: Theme.dark ? Qt.rgba(0, 0, 0, 0.35) : Qt.rgba(20 / 255, 22 / 255, 40 / 255, 0.18) }

    enter: Transition {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.fast }
        NumberAnimation { property: "scale"; from: 0.98; to: 1; duration: Theme.medium; easing.type: Theme.ease }
    }
    exit: Transition { NumberAnimation { property: "opacity"; to: 0; duration: Theme.fast } }

    background: Rectangle {
        radius: Theme.radiusPanel
        color: Theme.surfaceRaised
        border.width: 1
        border.color: Theme.borderStrong
        Rectangle {  // soft shadow ring
            z: -1
            anchors.fill: parent
            anchors.margins: -1
            radius: parent.radius + 1
            color: "transparent"
            border.width: 6
            border.color: Theme.shadow
            opacity: 0.6
        }
    }

    function openWith(text) {
        input.text = text || ""
        results.currentIndex = 0
        open()
    }
    onOpened: { input.forceActiveFocus(); input.selectAll(); results.currentIndex = 0 }

    // ---- what can be run ----
    function commands() {
        const d = pal.doc
        const list = [
            { g: qsTr("Actions"), icon: "assistant", label: qsTr("Describe a scene to the assistant…"), hint: "", run: () => pal.askAssistant("") },
            { g: qsTr("Actions"), icon: "add", label: qsTr("New Quick scene"), hint: "Ctrl+N", run: () => studio.newScene("quick") },
            { g: qsTr("Actions"), icon: "add", label: qsTr("New scene: one video + one audio path"), hint: "", run: () => studio.newScene("simple") },
            { g: qsTr("Actions"), icon: "add", label: qsTr("New scene with filters"), hint: "", run: () => studio.newScene("filters") },
            { g: qsTr("Actions"), icon: "add", label: qsTr("New blank scene"), hint: "", run: () => studio.newScene("blank") },
            { g: qsTr("Actions"), icon: "importFile", label: qsTr("Import a scene from a file…"), hint: "", run: () => pal.importScene() }
        ]
        if (d) list.push(
            { g: qsTr("Actions"), icon: "save", label: qsTr("Save “%1”").arg(d.name), hint: "Ctrl+S", run: () => d.save(), off: !d.dirty || d.readOnly },
            { g: qsTr("Actions"), icon: "quick", label: qsTr("Switch to Quick mode"), hint: "Ctrl+1", run: () => studio.page = "quick" },
            { g: qsTr("Actions"), icon: "graph", label: qsTr("Switch to Advanced mode"), hint: "Ctrl+2", run: () => studio.page = "graph" },
            { g: qsTr("Actions"), icon: "play", label: qsTr("Run Scene Test on “%1”").arg(d.name), hint: "F5", run: () => { studio.page = "test"; studio.sceneTest.run(d.document) } },
            { g: qsTr("Actions"), icon: "close", label: qsTr("Close “%1”").arg(d.name), hint: "Ctrl+W", run: () => studio.closeDoc(studio.currentIndex) })
        list.push(
            { g: qsTr("Go to"), icon: "home", label: qsTr("Home"), hint: "", run: () => studio.page = "home" },
            { g: qsTr("Go to"), icon: "library", label: qsTr("Preset library"), hint: "", run: () => studio.page = "library" },
            { g: qsTr("Go to"), icon: "play", label: qsTr("Scene Test"), hint: "", run: () => studio.page = "test" },
            { g: qsTr("Go to"), icon: "compare", label: qsTr("Compare scenes"), hint: "", run: () => studio.page = "diff" },
            { g: qsTr("Go to"), icon: "settings", label: qsTr("Settings"), hint: "", run: () => studio.page = "settings" },
            { g: qsTr("Go to"), icon: "checklist", label: qsTr("Self-test (check this PC and save results for testers)"), hint: "", run: () => studio.page = "selftest" },
            { g: qsTr("View"), icon: "menu", label: qsTr("Collapse or expand the sidebar"), hint: "Ctrl+B", run: () => pal.toggleSidebar() },
            { g: qsTr("View"), icon: "theme", label: qsTr("Theme: light"), hint: "", run: () => studio.theme = "light" },
            { g: qsTr("View"), icon: "theme", label: qsTr("Theme: dark"), hint: "", run: () => studio.theme = "dark" },
            { g: qsTr("View"), icon: "theme", label: qsTr("Theme: same as Windows"), hint: "", run: () => studio.theme = "system" },
            { g: qsTr("View"), icon: "info", label: studio.advancedUi ? qsTr("Hide advanced details") : qsTr("Show advanced details"), hint: "", run: () => studio.advancedUi = !studio.advancedUi },
            { g: qsTr("Help"), icon: "info", label: qsTr("Show the introduction again"), hint: "", run: () => pal.showWelcome() })
        return list
    }
    // Every word typed must appear somewhere in the label (any order, any case).
    function matches(label, words) {
        const l = label.toLowerCase()
        for (const w of words) if (l.indexOf(w) < 0) return false
        return true
    }
    readonly property var items: {
        if (!pal.visible) return []  // built when opened, not on every scene change while closed
        const words = input.text.toLowerCase().split(/\s+/).filter(w => w !== "")
        const scenes = studio.scenes.map(s => ({ g: qsTr("Scenes"), icon: "scene", label: s.name, hint: studio.advancedUi ? "r" + s.revision : "", run: () => studio.openScene(s.id) }))
        // With nothing typed, commands first; once searching, scenes first (that is what people look for).
        const all = words.length === 0 ? commands().concat(scenes) : scenes.concat(commands())
        const found = all.filter(c => !c.off && pal.matches(c.label, words))
        // Anything typed can also go to the assistant ("small clip for discord").
        if (words.length > 0) {
            const typed = input.text.trim()
            found.push({ g: qsTr("Assistant"), icon: "assistant", label: qsTr("Ask the assistant: “%1”").arg(typed), hint: "", run: () => pal.askAssistant(typed) })
        }
        return found
    }
    // The list view reads a ListModel (its sections need real roles); `items` keeps the actions.
    ListModel { id: rows }
    onItemsChanged: {
        rows.clear()
        for (let i = 0; i < items.length; ++i)
            rows.append({ g: items[i].g, glyph: items[i].icon, label: items[i].label, hint: items[i].hint })
        results.currentIndex = 0
    }
    function runCurrent() {
        const c = items[results.currentIndex]
        if (!c) return
        close()
        c.run()
    }

    ColumnLayout {
        id: contentCol
        anchors.fill: parent
        spacing: 6

        Item {
            Layout.fillWidth: true
            implicitHeight: 44
            Icon { id: icon; name: "search"; size: 16; color: Theme.text2; anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter } }
            TextField {
                id: input
                anchors { left: icon.right; leftMargin: 8; right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
                placeholderText: qsTr("Search scenes and commands")
                placeholderTextColor: Theme.text3
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: 16
                selectionColor: Theme.accentFill
                selectedTextColor: Theme.textOnAccent
                background: null
                Keys.onDownPressed: if (results.count > 0) results.currentIndex = Math.min(results.count - 1, results.currentIndex + 1)
                Keys.onUpPressed: if (results.count > 0) results.currentIndex = Math.max(0, results.currentIndex - 1)
                Keys.onReturnPressed: pal.runCurrent()
                Keys.onEnterPressed: pal.runCurrent()
                Accessible.name: qsTr("Search scenes and commands")
            }
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }

        ListView {
            id: results
            Layout.fillWidth: true
            Layout.preferredHeight: count === 0 ? 56 : Math.min(contentHeight, 9 * 38 + 3 * 28)
            Layout.fillHeight: true
            clip: true
            model: rows
            currentIndex: 0
            highlightMoveDuration: 0
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { }
            section.property: "g"
            section.delegate: Text {
                required property string section
                width: ListView.view.width
                topPadding: 10; bottomPadding: 4; leftPadding: 12
                text: section
                color: Theme.text3
                font.pixelSize: Theme.caption
                font.weight: Font.DemiBold
                font.capitalization: Font.AllUppercase
                font.letterSpacing: 0.6
            }
            delegate: ItemDelegate {
                id: row
                required property string glyph
                required property string label
                required property string hint
                required property int index
                width: ListView.view.width
                height: 38
                readonly property bool cur: ListView.isCurrentItem
                background: Rectangle {
                    radius: Theme.radiusControl
                    color: row.cur ? Theme.accentSoft : row.hovered ? Theme.hover : "transparent"
                }
                contentItem: RowLayout {
                    spacing: 10
                    Icon { name: row.glyph; size: 14; color: row.cur ? Theme.accentText : Theme.text2; Layout.preferredWidth: 18 }
                    Text {
                        Layout.fillWidth: true
                        text: row.label
                        elide: Text.ElideRight
                        color: row.cur ? Theme.accentText : Theme.text
                        font.weight: row.cur ? Font.DemiBold : Font.Normal
                    }
                    Text { text: row.hint; color: Theme.text3; font.pixelSize: Theme.caption; visible: text !== "" }
                    Icon { name: "enter"; size: 12; color: Theme.accentText; visible: row.cur }
                }
                onClicked: { results.currentIndex = index; pal.runCurrent() }
                Accessible.name: label
            }
            Text {
                anchors.centerIn: parent
                visible: results.count === 0
                topPadding: 16; bottomPadding: 16
                text: qsTr("Nothing matches “%1”").arg(input.text)
                color: Theme.text3
            }
        }
        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
        Text {
            Layout.fillWidth: true
            Layout.leftMargin: 12
            Layout.rightMargin: 12
            Layout.bottomMargin: 2
            text: qsTr("↑↓ to move · Enter to run · Esc to close")
            color: Theme.text3
            font.pixelSize: Theme.caption
        }
    }
}
