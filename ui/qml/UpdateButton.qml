import QtQuick
import QtQuick.Controls

// The small "Update" button at the top of Studio and Transcode (and in Settings), there while
// an update waits. `u` is the app's Updater.
//   available    "Update": downloads it; the app then closes, updates and reopens
//   ready        downloaded and checked. With automatic installs, "Restart to update": it also
//                installs by itself when Reflekt closes
//   downloading  after a click, "Updating… 42%". A background download shows nothing until ready.
PillButton {
    id: b
    property var u
    property string busyReason: ""  // why the app shouldn't close now (files encoding...): the click only says so
    property string note: ""        // why the last click did nothing, shown for a few seconds
    readonly property string st: u ? u.state : ""
    readonly property string version: u ? u.latestVersion : ""
    visible: st === "available" || st === "ready" || (st === "downloading" && u.installRequested)
    compact: true
    kind: "primary"
    glyph: "update"
    enabled: st !== "downloading"
    text: st === "downloading" ? qsTr("Updating… %1%").arg(Math.round(u.progress * 100))
        : st === "ready" && u.installsOnClose ? qsTr("Restart to update") : qsTr("Update")
    onClicked: {
        if (busyReason !== "") {
            note = busyReason
        } else {
            u.install()
            note = u.error
        }
        if (note !== "") noteTimer.restart()
    }
    Timer { id: noteTimer; interval: 6000; onTriggered: b.note = "" }
    ToolTip.visible: visible && (hovered || note !== "")
    ToolTip.delay: note !== "" ? 0 : 500
    ToolTip.text: note !== "" ? note
                : u && u.error !== "" ? u.error
                : st === "ready" && u.installsOnClose ? qsTr("Reflekt %1 is downloaded and installs when you close Reflekt. Click to install it now: the app closes, updates and reopens.").arg(version)
                : qsTr("Reflekt %1 is available. Click to install it: the app closes, updates and reopens.").arg(version)
    Accessible.description: ToolTip.text
}
