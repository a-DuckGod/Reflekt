import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

ApplicationWindow {
    id: win
    width: 1280
    height: 820
    minimumWidth: 900
    minimumHeight: 600
    visible: true
    flags: Qt.Window | Qt.FramelessWindowHint  // our own title bar, as in Studio
    title: (app.running && app.jobs.running > 0 ? qsTr("%1 running").arg(app.jobs.running) + " — " : "") + "Reflekt Transcode"
    color: Theme.bg  // solid: Mica is on the title bar only
    // Updating closes Transcode: not while files encode.
    readonly property string updateBlock: app.jobs.running > 0 ? qsTr("Wait until the running files finish, or pause the queue: updating closes Transcode.") : ""
    font.family: Theme.fontFamily
    font.pixelSize: Theme.body

    Component.onCompleted: {
        Theme.dark = Qt.binding(function() {
            return app.theme === "dark" || (app.theme === "system" && Qt.styleHints.colorScheme === Qt.ColorScheme.Dark)
        })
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
        midlight: Theme.borderStrong
        dark: Theme.accent
        light: Theme.accentSoft     // Basic style: highlighted list, popup and menu items...
        toolTipBase: Theme.surfaceRaised
        toolTipText: Theme.text
    }

    Shortcut { sequence: "Ctrl+O"; onActivated: queuePage.openFiles() }
    Shortcut { sequence: "Ctrl+Return"; onActivated: app.running = !app.running }
    Shortcut { sequence: "Ctrl+1"; onActivated: app.page = "queue" }
    Shortcut { sequence: "Ctrl+2"; onActivated: app.page = "watch" }
    Shortcut { sequence: "Ctrl+3"; onActivated: app.page = "settings" }

    // The title bar: the window has no Windows frame. Drag anywhere empty to move it (Aero snap
    // included), double-click to maximise; the caption buttons sit at the right edge.
    header: Rectangle {
        implicitHeight: 48
        color: Theme.surface
        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border }
        Item {  // empty space: declared first, so every control sits on top of it
            anchors.fill: parent
            DragHandler {
                target: null
                grabPermissions: PointerHandler.CanTakeOverFromAnything
                onActiveChanged: if (active) win.startSystemMove()
            }
            TapHandler { acceptedButtons: Qt.LeftButton; onDoubleTapped: captionButtons.toggleMax() }
        }
        CaptionButtons {
            id: captionButtons
            window: win
            anchors { right: parent.right; top: parent.top; bottom: parent.bottom; bottomMargin: 1 }
        }
        RowLayout {
            anchors { left: parent.left; right: captionButtons.left; top: parent.top; bottom: parent.bottom }
            anchors.leftMargin: Theme.s4
            anchors.rightMargin: Theme.s3
            spacing: Theme.s3
            Image {  // the app mark (assets/logo.svg), rasterised at the display's own scale
                source: "../assets/logo.svg"
                Layout.preferredWidth: 24
                Layout.preferredHeight: 24
                sourceSize: Qt.size(24 * Screen.devicePixelRatio, 24 * Screen.devicePixelRatio)
                smooth: true
                mipmap: true
                Accessible.ignored: true
            }
            Text { text: "Reflekt Transcode"; color: Theme.text; font.pixelSize: 16; font.family: Theme.fontDisplay; font.weight: Font.DemiBold }
            Item { width: Theme.s4 }
            SegmentedControl {
                options: [{ value: "queue", text: qsTr("Queue") }, { value: "watch", text: qsTr("Watch folders") },
                          { value: "settings", text: qsTr("Settings") }]
                current: app.page
                onPicked: v => app.page = v
                Accessible.name: qsTr("Page")
            }
            Item { Layout.fillWidth: true }
            UpdateButton { u: updater; busyReason: win.updateBlock }
            Text {
                color: Theme.text2
                font.pixelSize: Theme.caption
                text: app.jobs.count === 0 ? "" : qsTr("%1 waiting · %2 running · %3 done · %4 failed").arg(app.jobs.pending).arg(app.jobs.running).arg(app.jobs.done).arg(app.jobs.failed)
            }
            PillButton { text: qsTr("Cancel all"); visible: app.jobs.running > 0 || app.jobs.pending > 0; onClicked: app.cancelAll() }
            PillButton {
                kind: "primary"
                text: app.running ? qsTr("Pause") : qsTr("Start")
                enabled: app.coreOk
                onClicked: app.running = !app.running
                ToolTip.visible: hovered
                ToolTip.text: app.running ? qsTr("Finish the running files, start no new ones (Ctrl+Enter)") : qsTr("Start the queue (Ctrl+Enter)")
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        Rectangle {
            Layout.fillWidth: true
            Layout.margins: Theme.s4
            Layout.bottomMargin: 0
            radius: Theme.radiusCard
            visible: !app.coreOk
            color: Qt.rgba(Theme.err.r, Theme.err.g, Theme.err.b, 0.12)
            implicitHeight: coreErr.implicitHeight + 2 * Theme.s3
            Text { id: coreErr; anchors.fill: parent; anchors.margins: Theme.s3; wrapMode: Text.Wrap; color: Theme.err; text: qsTr("The Reflekt core could not start: %1").arg(app.coreError) }
        }
        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: app.page === "watch" ? 1 : app.page === "settings" ? 2 : 0
            QueuePage { id: queuePage }
            WatchPage { }
            SettingsPage { updateBlock: win.updateBlock }
        }
    }

    footer: Rectangle {
        implicitHeight: 28
        color: Theme.surface
        Rectangle { anchors.top: parent.top; width: parent.width; height: 1; color: Theme.border }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.s3
            anchors.rightMargin: Theme.s3
            Text { color: Theme.text2; font.pixelSize: Theme.caption; text: "FFmpeg " + (app.ffmpeg.version || "–") + " · " + (app.ffmpeg.license || "") }
            Item { Layout.fillWidth: true }
            Text {
                color: Theme.text2
                font.pixelSize: Theme.caption
                text: app.watch.entries.filter(e => e.enabled).length ? qsTr("Watching %n folder(s)", "", app.watch.entries.filter(e => e.enabled).length) : ""
            }
        }
    }

    Rectangle {
        id: toast
        property string shown: ""
        Connections { target: app; function onToastChanged() { if (app.toast !== "") toast.shown = app.toast } }
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 40
        color: Theme.surfaceRaised
        border.width: 1
        border.color: Theme.borderStrong
        width: toastText.implicitWidth + 32
        height: 40
        radius: height / 2
        opacity: app.toast !== "" ? 1 : 0
        visible: opacity > 0 && shown !== ""
        Behavior on opacity { NumberAnimation { duration: Theme.medium } }
        Text { id: toastText; anchors.centerIn: parent; text: toast.shown; color: Theme.text }
        Accessible.role: Accessible.AlertMessage
        Accessible.name: app.toast
    }

    // Resize grips along the edges, over the title bar too (the window's root item).
    ResizeGrips { window: win; parent: win.contentItem.parent }

    // Keyboard focus ring for every control (only while navigating with the keyboard).
    FocusOverlay {
        parent: win.contentItem.parent  // the window's root item (the popup overlay is hidden while no popup is open)
        target: win.activeFocusItem
        active: inputMode.keyboard
    }
}
