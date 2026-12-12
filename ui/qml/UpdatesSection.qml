import QtQuick
import QtQuick.Layouts

// "Updates" block for the Settings pages of Studio and Transcode.
// `u` is the app's Updater (context property `updater`).
ColumnLayout {
    id: sec
    property var u
    property string busyReason: ""  // why updating must wait now (Transcode: files encoding)
    readonly property bool waiting: sec.u.state === "available" || sec.u.state === "ready"
    Layout.fillWidth: true
    spacing: Theme.s2

    SectionHeader { text: qsTr("Updates") }
    Text {
        visible: !sec.u.configured
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        color: Theme.text3
        font.pixelSize: Theme.caption
        text: qsTr("Version %1. This build has no update address or key, so it doesn't check for updates.").arg(sec.u.currentVersion)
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
            Text { text: qsTr("Install updates automatically"); color: sec.u.autoCheck ? Theme.text : Theme.text3; Layout.fillWidth: true }
            ToggleSwitch {
                enabled: sec.u.autoCheck
                checked: sec.u.autoInstall
                onToggled: sec.u.autoInstall = checked
                Accessible.name: qsTr("Install updates automatically")
            }
        }
        Text {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Theme.text3
            font.pixelSize: Theme.caption
            text: !sec.u.installedCopy ? qsTr("This copy runs from a build folder: it offers updates, but never installs them by itself.")
                : !sec.u.autoCheck ? qsTr("Reflekt looks for new versions only when you click Check now.")
                : sec.u.installsOnClose ? qsTr("New versions download in the background and install when you close Reflekt.")
                : qsTr("When a new version is out, an Update button appears at the top of the window.")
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
                    case "downloading": return qsTr("Downloading Reflekt %1… %2%").arg(sec.u.latestVersion).arg(Math.round(sec.u.progress * 100))
                    case "ready": return sec.u.installsOnClose ? qsTr("Reflekt %1 is downloaded and installs when you close Reflekt.").arg(sec.u.latestVersion)
                                                               : qsTr("Reflekt %1 is downloaded (you have %2).").arg(sec.u.latestVersion).arg(sec.u.currentVersion)
                    case "error": return sec.u.error
                    }
                    return qsTr("Version %1.").arg(sec.u.currentVersion) + (sec.u.lastChecked ? " " + qsTr("Last checked %1.").arg(new Date(sec.u.lastChecked).toLocaleString(Qt.locale(), Locale.ShortFormat)) : "")
                }
            }
            PillButton { compact: true; text: qsTr("Check now"); enabled: sec.u.state !== "checking" && sec.u.state !== "downloading"; onClicked: sec.u.checkNow() }
            UpdateButton { u: sec.u; busyReason: sec.busyReason }
        }
        Text { visible: sec.waiting && sec.u.error !== ""; Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.warn; text: sec.u.error }
        Text {
            visible: sec.waiting && sec.u.notes !== ""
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
            text: qsTr("Updates are signed: Reflekt installs only what its own key signed. Installing asks Windows for administrator rights once; your scenes and settings stay.")
        }
    }
}
