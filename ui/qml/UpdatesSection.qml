import QtQuick
import QtQuick.Layouts

// "Updates" block for the Settings pages of Studio and Transcode.
// `u` is the app's Updater (context property `updater`).
ColumnLayout {
    id: sec
    property var u
    Layout.fillWidth: true
    spacing: Theme.s2

    SectionHeader { text: qsTr("Updates") }
    Text {
        visible: !sec.u.configured
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        color: Theme.text3
        font.pixelSize: Theme.caption
        text: qsTr("Version %1. This build has no update address, so it doesn't check for updates.").arg(sec.u.currentVersion)
    }
    ColumnLayout {
        visible: sec.u.configured
        Layout.fillWidth: true
        spacing: Theme.s2
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Check for updates automatically"); color: Theme.text; Layout.fillWidth: true }
            ToggleSwitch { checked: sec.u.autoCheck; onToggled: sec.u.autoCheck = checked; Accessible.name: qsTr("Check for updates automatically") }
        }
        RowLayout {
            Layout.fillWidth: true
            Text {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: sec.u.state === "error" ? Theme.err : Theme.text2
                text: {
                    switch (sec.u.state) {
                    case "checking": return qsTr("Checking…")
                    case "upToDate": return qsTr("Reflekt %1 is up to date.").arg(sec.u.currentVersion)
                    case "available": return qsTr("Reflekt %1 is available (you have %2).").arg(sec.u.latestVersion).arg(sec.u.currentVersion)
                    case "downloading": return qsTr("Downloading… %1%").arg(Math.round(sec.u.progress * 100))
                    case "error": return sec.u.error
                    }
                    return qsTr("Version %1.").arg(sec.u.currentVersion) + (sec.u.lastChecked ? " " + qsTr("Last checked %1.").arg(new Date(sec.u.lastChecked).toLocaleString(Qt.locale(), Locale.ShortFormat)) : "")
                }
            }
            PillButton { compact: true; text: qsTr("Check now"); enabled: sec.u.state !== "checking" && sec.u.state !== "downloading"; onClicked: sec.u.checkNow() }
            PillButton { compact: true; kind: "primary"; visible: sec.u.state === "available"; text: qsTr("Install"); onClicked: sec.u.install() }
        }
        Text { visible: sec.u.state === "available" && sec.u.error !== ""; Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.warn; text: sec.u.error }
        Text {
            visible: sec.u.state === "available" && sec.u.notes !== ""
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Theme.text2
            font.pixelSize: Theme.caption
            text: sec.u.notes
        }
        Text {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Theme.text3
            font.pixelSize: Theme.caption
            text: qsTr("Updates are signed; Reflekt installs only what its own key signed. Installing asks for administrator rights once and closes Studio and Transcode; your scenes and settings stay.")
        }
    }
}
