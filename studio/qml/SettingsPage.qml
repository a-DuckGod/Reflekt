import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Reflekt.Ui

Item {
    id: page

    FolderDialog {
        id: ffDialog
        title: qsTr("Folder with Reflekt's FFmpeg DLLs")
        onAccepted: { const p = studio.urlToLocalPath(selectedFolder); if (p !== "") studio.ffmpegDir = p }
    }

    ScrollView {
        id: sv
        objectName: "settingsScroll"
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true
        ColumnLayout {
            x: Theme.s4
            width: Math.min(720, sv.availableWidth - 2 * Theme.s4)
            spacing: Theme.s2

            Item { height: Theme.s3 }
            Text { text: qsTr("Settings"); color: Theme.text; font.pixelSize: Theme.title; font.family: Theme.fontDisplay; font.weight: Font.DemiBold }

            SectionHeader { text: qsTr("Appearance") }
            RowLayout {
                Text { text: qsTr("Theme"); color: Theme.text; Layout.preferredWidth: 180 }
                BoundComboBox {
                    Layout.preferredWidth: 220
                    readonly property var v: ["system", "light", "dark"]
                    model: [qsTr("Follow Windows"), qsTr("Light"), qsTr("Dark")]
                    boundIndex: Math.max(0, v.indexOf(studio.theme))
                    onActivated: i => studio.theme = v[i]
                    Accessible.name: qsTr("Theme")
                }
            }
            RowLayout {
                Text { text: qsTr("Language"); color: Theme.text; Layout.preferredWidth: 180 }
                BoundComboBox {
                    Layout.preferredWidth: 220
                    readonly property var v: ["en", "tr"]
                    model: ["English", "Türkçe"]
                    boundIndex: Math.max(0, v.indexOf(studio.language))
                    onActivated: i => studio.language = v[i]
                    Accessible.name: qsTr("Language")
                }
            }
            Text { color: Theme.text3; font.pixelSize: Theme.caption; text: studio.micaActive ? qsTr("Windows' Mica backdrop shows behind the panels.") : qsTr("Reflekt's own backdrop (Mica is unavailable or turned off).") }

            RowLayout {
                Layout.topMargin: Theme.s2
                Text { text: qsTr("Show advanced details"); color: Theme.text; Layout.preferredWidth: 180 }
                ToggleSwitch { checked: studio.advancedUi; onToggled: studio.advancedUi = checked; Accessible.name: qsTr("Show advanced details") }
                Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text3; font.pixelSize: Theme.caption
                       text: qsTr("Version numbers, the scene's JSON, FFmpeg details in the status bar, and the details panel on the Quick page. Nothing is removed when off.") }
            }
            RowLayout {
                Text { text: qsTr("Introduction"); color: Theme.text; Layout.preferredWidth: 180 }
                PillButton { compact: true; text: qsTr("Show the introduction again"); onClicked: ApplicationWindow.window.openWelcome(0) }
            }

            SectionHeader { text: qsTr("Assistant") }
            RowLayout {
                Text { text: qsTr("Use free online AI"); color: Theme.text; Layout.preferredWidth: 180 }
                ToggleSwitch {
                    checked: assistant.onlineEnabled
                    enabled: !assistant.offlineForced
                    onToggled: { assistant.onlineEnabled = checked; assistant.consentAsked = true }
                    Accessible.name: qsTr("Use free online AI")
                }
                Item { Layout.fillWidth: true }
            }
            Text {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: Theme.text3
                font.pixelSize: Theme.caption
                text: qsTr("On: your description and your graphics card model go to OVHcloud's free AI models (oai.endpoints.kepler.ai.cloud.ovh.net), or to Kilo's free models (ai-gateway.kilo.ai) when OVHcloud is busy. No account or key is needed, and no files, paths or names are sent, but these free services may keep or learn from what they receive. Off: the assistant uses Reflekt's built-in rules, which work offline and understand common requests.")
            }

            SectionHeader { text: qsTr("Logging") }
            RowLayout {
                Text { text: qsTr("Detail"); color: Theme.text; Layout.preferredWidth: 180 }
                BoundComboBox {
                    Layout.preferredWidth: 220
                    model: [qsTr("Errors"), qsTr("Warnings"), qsTr("Info"), qsTr("Debug"), qsTr("Trace")]
                    boundIndex: studio.logLevel
                    onActivated: i => studio.logLevel = i
                    Accessible.name: qsTr("Log detail")
                }
            }
            RowLayout {
                Text { text: qsTr("Write log files"); color: Theme.text; Layout.preferredWidth: 180 }
                ToggleSwitch { checked: studio.logToFile; onToggled: studio.logToFile = checked; Accessible.name: qsTr("Write log files") }
            }
            RowLayout {
                Text { text: qsTr("Keep logs for"); color: Theme.text; Layout.preferredWidth: 180 }
                SpinBox { from: 1; to: 365; value: studio.logRetentionDays; editable: true; onValueModified: studio.logRetentionDays = value; Accessible.name: qsTr("Days to keep logs") }
                Text { text: qsTr("days"); color: Theme.text2 }
                Item { Layout.fillWidth: true }
                PillButton { compact: true; text: qsTr("Open log folder"); onClicked: studio.openLogFolder() }
            }

            SectionHeader { text: qsTr("FFmpeg") }
            GridLayout {
                columns: 2
                columnSpacing: Theme.s4
                rowSpacing: 4
                Text { text: qsTr("Version"); color: Theme.text2 }
                Text { text: studio.ffmpeg.version || "–"; color: Theme.text; font.family: Theme.mono }
                Text { text: qsTr("Licence"); color: Theme.text2 }
                Text { text: (studio.ffmpeg.license || "–") + (studio.ffmpeg.nonfree ? " · nonfree" : ""); color: studio.ffmpeg.nonfree ? Theme.warn : Theme.text }
                Text { text: qsTr("Loaded from"); color: Theme.text2 }
                Text { text: studio.ffmpeg.dir || "–"; color: Theme.text; font.family: Theme.mono; font.pixelSize: 12; elide: Text.ElideMiddle; Layout.maximumWidth: 480 }
            }
            RowLayout {
                Layout.fillWidth: true
                Field { Layout.fillWidth: true; text: studio.ffmpegDir; placeholderText: qsTr("Default (next to reflekt_core.dll)"); onEditingFinished: studio.ffmpegDir = text; Accessible.name: qsTr("FFmpeg folder") }
                PillButton { compact: true; text: qsTr("Browse…"); onClicked: ffDialog.open() }
                PillButton { compact: true; kind: "ghost"; text: qsTr("Default"); enabled: studio.ffmpegDir !== ""; onClicked: studio.ffmpegDir = "" }
            }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text3; font.pixelSize: Theme.caption; text: qsTr("Takes effect after Studio and Premiere restart. The folder must hold Reflekt's renamed DLLs (rkcodec-62.dll and friends).") }

            SectionHeader { text: qsTr("Hardware") }
            Repeater {
                model: studio.system.gpus || []
                delegate: Text { required property var modelData; color: Theme.text; text: modelData.name + " · " + modelData.vramMB + " MB" }
            }
            Flow {
                Layout.fillWidth: true
                spacing: 6
                Repeater {
                    model: studio.hardwareSummary
                    delegate: Chip { required property string modelData; text: modelData; tone: modelData.indexOf("–") >= 0 ? Theme.text3 : Theme.ok; filled: modelData.indexOf("–") < 0 }
                }
            }
            Text { color: Theme.text3; font.pixelSize: Theme.caption; text: qsTr("Encoders are test-opened at start-up; only the ones that opened are offered as GPU options.") }

            SectionHeader { text: qsTr("Storage") }
            RowLayout {
                Layout.fillWidth: true
                Text { Layout.fillWidth: true; text: studio.storeDir; color: Theme.text; font.family: Theme.mono; font.pixelSize: 12; elide: Text.ElideMiddle }
                PillButton { compact: true; text: qsTr("Open"); onClicked: studio.openFolder(studio.storeDir) }
            }

            UpdatesSection { u: updater }

            SectionHeader { text: qsTr("About") }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text2; text: qsTr("Reflekt Studio — scene editor for the Reflekt exporter. Free software under the GNU GPL v3. Uses FFmpeg (GPL build) and Qt.") }
            Item { height: Theme.s6 }
        }
    }
}
