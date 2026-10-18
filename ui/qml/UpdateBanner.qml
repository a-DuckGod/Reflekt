import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Slim bar at the top of the window when an update is ready to install.
Rectangle {
    id: bar
    property var u
    property bool dismissed: false
    signal openSettings()
    visible: !dismissed && !!u && (u.state === "available" || u.state === "downloading")
    implicitHeight: visible ? 40 : 0
    color: Theme.accentSoft
    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.s4
        anchors.rightMargin: Theme.s3
        spacing: Theme.s2
        Text {
            Layout.fillWidth: true
            elide: Text.ElideRight
            color: Theme.text
            text: bar.u && bar.u.state === "downloading" ? qsTr("Downloading Reflekt %1… %2%").arg(bar.u.latestVersion).arg(Math.round(bar.u.progress * 100))
                                                         : qsTr("Reflekt %1 is available.").arg(bar.u ? bar.u.latestVersion : "")
        }
        PillButton { compact: true; kind: "ghost"; text: qsTr("What's new"); visible: !!bar.u && bar.u.state === "available"; onClicked: bar.openSettings() }
        PillButton { compact: true; kind: "primary"; text: qsTr("Install"); visible: !!bar.u && bar.u.state === "available"; onClicked: bar.u.install() }
        PillButton { compact: true; kind: "ghost"; text: "×"; visible: !!bar.u && bar.u.state === "available"; onClicked: bar.dismissed = true; Accessible.name: qsTr("Later") }
    }
    Accessible.role: Accessible.AlertMessage
}
