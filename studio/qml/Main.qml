import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtCore
import Reflekt.Ui

ApplicationWindow {
    id: win
    width: 1440
    height: 900
    minimumWidth: 1100
    minimumHeight: 700
    visible: true
    flags: Qt.Window | Qt.FramelessWindowHint
    title: (doc ? doc.name + (doc.dirty ? " •" : "") + " — " : "") + "Reflekt Studio"
    color: studio.micaActive ? "transparent" : Theme.bg  // transparent: the system backdrop (Mica) shows between the panels
    font.family: Theme.fontFamily
    font.pixelSize: Theme.body

    property var doc: studio.current
    property string selectedNode: ""
    readonly property bool docPage: studio.page === "quick" || studio.page === "graph"
    readonly property bool narrow: width < 1280

    property bool sidebarCollapsed: false
    // The right-hand details panel on the Quick page (always there in Advanced mode).
    property bool detailsOpen: false
    readonly property bool inspectorShown: docPage && !!doc && (studio.page === "graph" || studio.advancedUi || detailsOpen)
    // Which AssistantBox follows the shared assistant (null: any of them).
    property Item assistantOwner: null

    onDocChanged: selectedNode = ""

    Settings {
        category: "window"
        property alias sidebarCollapsed: win.sidebarCollapsed
    }

    function openPalette(text) { palette_.openWith(text) }
    function closePalette() { palette_.close() }
    function openWelcome(step) { welcome.openAt(step) }
    function closeWelcome() { welcome.close() }
    // Home, with the assistant's box focused (and the text sent, when there is some).
    function askAssistant(text) {
        studio.page = "home"
        Qt.callLater(() => {
            homePage.assistantBox.focusInput()
            if (text) homePage.assistantBox.submit(text)
        })
    }
    // Screenshots: the assistant in a canned state, on Home or the Quick page ("done+more": the
    // draft's More options open).
    function assistantDemo(kind) {
        assistantOwner = null
        assistant.showDemo(kind.split("+")[0])
        if (kind.indexOf("+more") >= 0) Qt.callLater(() => { homePage.assistantBox.draftMore = true })
    }
    // Screenshots: menus and folded sections open without touching the saved settings.
    function openNewMenu() { sidebar.openNewMenu() }
    function closeMenus() { sidebar.closeMenus() }
    property bool quickMoreForced: false

    CommandPalette {
        id: palette_
        doc: win.doc
        onToggleSidebar: win.sidebarCollapsed = !win.sidebarCollapsed
        onImportScene: sidebar.importScene()
        onAskAssistant: text => win.askAssistant(text)
        onShowWelcome: welcome.openAt(0)
    }

    WelcomeOverlay {
        id: welcome
        onFinished: choice => {
            if (choice === "describe") win.askAssistant("")
            else if (choice === "quick") studio.newScene("quick")
            else if (choice === "presets") studio.page = "library"
        }
    }

    Component.onCompleted: {
        Theme.translucent = true  // Studio's chrome is glass: floating panels over the backdrop
        Theme.dark = Qt.binding(function() {
            return studio.theme === "dark" || (studio.theme === "system" && Qt.styleHints.colorScheme === Qt.ColorScheme.Dark)
        })
        // First run: a short, skippable introduction (never during the screenshot run).
        if (!studio.welcomeSeen && !studio.selfTest) Qt.callLater(() => welcome.openAt(0))
    }

    palette {
        window: Theme.surfaceSolid
        windowText: Theme.text
        base: Theme.surfaceSolid
        alternateBase: Theme.surface
        text: Theme.text
        button: Theme.surfaceSolid
        buttonText: Theme.text
        highlight: Theme.accent
        highlightedText: Theme.text   // ...readable on that soft tint in both themes
        placeholderText: Theme.text3
        mid: Theme.border
        midlight: Theme.borderStrong  // Basic style: unchecked Switch track
        dark: Theme.accent          // Basic style: checked Switch track, Slider fill
        light: Theme.accentSoft     // Basic style: highlighted list, popup and menu items...
        toolTipBase: Theme.surfaceRaised
        toolTipText: Theme.text
    }

    // ---- keyboard ----
    Shortcut { sequences: [StandardKey.Save]; enabled: !!win.doc; onActivated: win.doc.save() }
    Shortcut { sequences: [StandardKey.Undo]; enabled: !!win.doc && win.doc.canUndo; onActivated: win.doc.undo() }
    // Not StandardKey.Redo: on Windows it already contains Ctrl+Y, and a duplicate makes the shortcut ambiguous (never fires).
    Shortcut { sequences: ["Ctrl+Y", "Ctrl+Shift+Z"]; enabled: !!win.doc && win.doc.canRedo; onActivated: win.doc.redo() }
    Shortcut { sequence: "Ctrl+W"; enabled: studio.currentIndex >= 0; onActivated: studio.closeDoc(studio.currentIndex) }
    Shortcut { sequence: "Ctrl+N"; onActivated: studio.newScene("quick") }
    Shortcut { sequence: "Ctrl+1"; onActivated: studio.page = "quick" }
    Shortcut { sequence: "Ctrl+2"; onActivated: studio.page = "graph" }
    Shortcut { sequences: ["Ctrl+K", "Ctrl+P"]; onActivated: palette_.visible ? palette_.close() : win.openPalette("") }
    Shortcut { sequence: "Ctrl+B"; onActivated: win.sidebarCollapsed = !win.sidebarCollapsed }
    Shortcut { sequence: "Ctrl+I"; enabled: studio.page === "quick" && !studio.advancedUi; onActivated: win.detailsOpen = !win.detailsOpen }
    Shortcut { sequence: "F5"; enabled: !!win.doc; onActivated: { studio.page = "test"; studio.sceneTest.run(win.doc.document) } }

    background: Backdrop { visible: !studio.micaActive }  // our own backdrop where Windows has none to give

    TitleBar {
        id: titleBar
        window: win
        sidebarCollapsed: win.sidebarCollapsed
        onToggleSidebar: win.sidebarCollapsed = !win.sidebarCollapsed
        onOpenPalette: win.openPalette("")
        anchors { left: parent.left; right: parent.right; top: parent.top }
    }

    // Resize grips: the window has no native frame.
    Repeater {
        model: [
            { e: Qt.LeftEdge, x: 0, y: 6, w: 5, h: -12, c: Qt.SizeHorCursor },
            { e: Qt.RightEdge, x: -5, y: 6, w: 5, h: -12, c: Qt.SizeHorCursor },
            { e: Qt.TopEdge, x: 6, y: 0, w: -12, h: 5, c: Qt.SizeVerCursor },
            { e: Qt.BottomEdge, x: 6, y: -5, w: -12, h: 5, c: Qt.SizeVerCursor },
            { e: Qt.LeftEdge | Qt.TopEdge, x: 0, y: 0, w: 6, h: 6, c: Qt.SizeFDiagCursor },
            { e: Qt.RightEdge | Qt.TopEdge, x: -6, y: 0, w: 6, h: 6, c: Qt.SizeBDiagCursor },
            { e: Qt.LeftEdge | Qt.BottomEdge, x: 0, y: -6, w: 6, h: 6, c: Qt.SizeBDiagCursor },
            { e: Qt.RightEdge | Qt.BottomEdge, x: -6, y: -6, w: 6, h: 6, c: Qt.SizeFDiagCursor }
        ]
        delegate: MouseArea {
            required property var modelData
            enabled: win.visibility !== Window.Maximized
            x: modelData.x < 0 ? win.width + modelData.x : modelData.x
            y: modelData.y < 0 ? win.height + modelData.y : modelData.y
            width: modelData.w < 0 ? win.width + modelData.w - modelData.x : modelData.w
            height: modelData.h < 0 ? win.height + modelData.h - modelData.y : modelData.h
            z: 100
            cursorShape: modelData.c
            onPressed: win.startSystemResize(modelData.e)
        }
    }

    RowLayout {
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom; top: titleBar.bottom }
        anchors.leftMargin: Theme.gap; anchors.rightMargin: Theme.gap; anchors.bottomMargin: Theme.gap
        spacing: Theme.gap

        Sidebar {
            id: sidebar
            objectName: "sidebar"
            Layout.fillHeight: true
            collapsed: win.sidebarCollapsed
            Layout.preferredWidth: collapsed ? 56 : 248
            Behavior on Layout.preferredWidth { NumberAnimation { duration: Theme.medium; easing.type: Theme.ease } }
            onOpenPalette: win.openPalette("")
            onAskAssistant: win.askAssistant("")
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.gap

            SceneTabs {
                Layout.fillWidth: true
                doc: win.doc
            }

            // The page sheet: banners and the current page share one glass panel, so every
            // piece of page text sits on a panel (never on the bare backdrop).
            GlassPanel {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 1  // inside the hairline border
                    spacing: 0

                    // ---- banners ----
                    // Inset rounded cards, not full-width strips: a square strip's corners
                    // poked out past the sheet's rounded corners (clip is rectangular).
                    UpdateBanner { Layout.fillWidth: true; Layout.margins: Theme.s2; Layout.bottomMargin: 0; radius: Theme.radiusCard; u: updater; onOpenSettings: studio.page = "settings" }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.margins: Theme.s2; Layout.bottomMargin: 0
                        radius: Theme.radiusCard
                        visible: !studio.coreOk
                        color: Qt.rgba(Theme.err.r, Theme.err.g, Theme.err.b, 0.12)
                        implicitHeight: coreErr.implicitHeight + 16
                        Text {
                            id: coreErr
                            anchors.fill: parent; anchors.margins: 8
                            wrapMode: Text.Wrap
                            color: Theme.err
                            text: qsTr("The Reflekt core could not start: %1").arg(studio.coreError)
                        }
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.margins: Theme.s2; Layout.bottomMargin: 0
                        radius: Theme.radiusCard
                        visible: !!win.doc && (win.doc.changedOnDisk || win.doc.saveError !== "")
                        color: Qt.rgba(Theme.warn.r, Theme.warn.g, Theme.warn.b, 0.12)
                        implicitHeight: 44
                        RowLayout {
                            anchors.fill: parent; anchors.leftMargin: Theme.s4; anchors.rightMargin: Theme.s4
                            Text {
                                Layout.fillWidth: true
                                color: Theme.warn
                                elide: Text.ElideRight
                                text: win.doc ? (win.doc.changedOnDisk ? qsTr("This scene was changed elsewhere (Premiere, another window) while you were editing it.")
                                                                       : qsTr("Not saved: %1").arg(win.doc.saveError)) : ""
                            }
                            PillButton { compact: true; text: qsTr("Load their version"); visible: !!win.doc && win.doc.changedOnDisk; onClicked: win.doc.reloadFromStore() }
                            PillButton { compact: true; text: qsTr("Keep mine"); visible: !!win.doc && win.doc.changedOnDisk; onClicked: win.doc.overwriteStore() }
                        }
                    }

                    StackLayout {
                        id: pages
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        // A page change settles in over a few frames instead of snapping. While it
                        // fades the page is one texture: fading its items one by one made the
                        // renderer rebuild every text and card each frame (11 ms a frame on the
                        // Library page, two refreshes at 180 Hz).
                        layer.enabled: pageIn.running
                        onCurrentIndexChanged: pageIn.restart()
                        NumberAnimation { id: pageIn; target: pages; property: "opacity"; from: 0.0; to: 1.0; duration: Theme.medium; easing.type: Theme.ease }
                        currentIndex: {
                            if (studio.page === "home" || (win.docPage && !win.doc)) return 0
                            switch (studio.page) {
                            case "quick": return 1
                            case "graph": return 2
                            case "test": return 3
                            case "library": return 4
                            case "diff": return 5
                            case "settings": return 6
                            }
                            return 0
                        }

                        // 0: Home (also what shows with no scene open)
                        HomePage { id: homePage }
                        // Lazy pages: only instantiate each tab when first opened, keeping startup light and
                        // avoiding resize relayout of unvisited screens.
                        component LazyPage: Loader {
                            property int pageIndex: -1
                            property bool visited: false
                            readonly property bool activePage: pages.currentIndex === pageIndex
                            onActivePageChanged: if (activePage) visited = true
                            Component.onCompleted: if (activePage) visited = true
                            active: visited
                        }

                        // 1..6: pages
                        LazyPage { pageIndex: 1; sourceComponent: Component { QuickPage { doc: win.doc } } }
                        LazyPage {
                            pageIndex: 2
                            sourceComponent: Component {
                                GraphPage {
                                    doc: win.doc
                                    selected: win.selectedNode
                                    onSelect: id => win.selectedNode = id
                                }
                            }
                        }
                        LazyPage { pageIndex: 3; sourceComponent: Component { SceneTestPage { doc: win.doc } } }
                        LazyPage { pageIndex: 4; sourceComponent: Component { LibraryPage { } } }
                        LazyPage { pageIndex: 5; sourceComponent: Component { DiffPage { } } }
                        LazyPage { pageIndex: 6; sourceComponent: Component { SettingsPage { } } }
                    }
                }
            }
        }

        Inspector {
            id: inspector
            objectName: "inspector"
            Layout.fillHeight: true
            Layout.preferredWidth: win.narrow ? 320 : 360
            visible: win.inspectorShown
            doc: win.doc
            nodeId: studio.page === "graph" ? win.selectedNode : ""
            onClearSelection: win.selectedNode = ""
        }
    }

    footer: Item {
        implicitHeight: status.implicitHeight + Theme.gap
        StatusBar {
            id: status
            doc: win.docPage ? win.doc : null  // the scene's problems and size only while it is on screen
            anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: Theme.gap; rightMargin: Theme.gap }
        }
    }

    // ---- toast ----
    Rectangle {
        id: toast
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 48
        radius: Theme.radiusCard
        color: Theme.surfaceRaised
        border.width: 1
        border.color: Theme.borderStrong
        width: toastText.implicitWidth + 32
        height: 40
        opacity: studio.toast !== "" ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: Theme.medium } }
        Text { id: toastText; anchors.centerIn: parent; text: studio.toast; color: Theme.text }
        Accessible.role: Accessible.AlertMessage
        Accessible.name: studio.toast
    }

    // Keyboard focus ring for every control (only while navigating with the keyboard).
    FocusOverlay {
        parent: win.contentItem.parent  // the window's root item (the popup overlay is hidden while no popup is open)
        target: win.activeFocusItem
        active: inputMode.keyboard
    }
}
