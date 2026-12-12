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

    header: Rectangle {
        implicitHeight: 56
        color: Theme.surface
        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.s4
            anchors.rightMargin: Theme.s4
            spacing: Theme.s3
            Rectangle { width: 22; height: 22; radius: 6; color: Theme.accent
                Text { anchors.centerIn: parent; text: "R"; color: Theme.textOnAccent; font.weight: Font.Bold } }
            Text { text: "Reflekt Transcode"; color: Theme.text; font.pixelSize: 16; font.family: Theme.fontDisplay; font.weight: Font.DemiBold }
            Item { width: Theme.s4 }
            Repeater {
                model: [["queue", qsTr("Queue")], ["watch", qsTr("Watch folders")], ["settings", qsTr("Settings")]]
                delegate: PillButton {
                    required property var modelData
                    kind: app.page === modelData[0] ? "primary" : "ghost"
                    text: modelData[1]
                    onClicked: app.page = modelData[0]
                }
            }
            Item { Layout.fillWidth: true }
            UpdateButton { u: updater; busyReason: win.updateBlock }
            Text {
                color: Theme.text2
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
            visible: !app.coreOk
            color: Qt.rgba(Theme.err.r, Theme.err.g, Theme.err.b, 0.12)
            implicitHeight: coreErr.implicitHeight + 16
            Text { id: coreErr; anchors.fill: parent; anchors.margins: 8; wrapMode: Text.Wrap; color: Theme.err; text: qsTr("The Reflekt core could not start: %1").arg(app.coreError) }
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
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 40
        radius: Theme.radiusCard
        color: Theme.surfaceRaised
        border.width: 1
        border.color: Theme.borderStrong
        width: toastText.implicitWidth + 32
        height: 40
        opacity: app.toast !== "" ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: Theme.medium } }
        Text { id: toastText; anchors.centerIn: parent; text: app.toast; color: Theme.text }
        Accessible.role: Accessible.AlertMessage
        Accessible.name: app.toast
    }

    // Keyboard focus ring for every control (only while navigating with the keyboard).
    FocusOverlay {
        parent: win.contentItem.parent  // the window's root item (the popup overlay is hidden while no popup is open)
        target: win.activeFocusItem
        active: inputMode.keyboard
    }
}
