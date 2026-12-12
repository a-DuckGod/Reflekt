import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

Item {
    id: page
    property string updateBlock: ""  // why updating must wait (see Main.qml)
    ScrollView {
        id: sv
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true
    ColumnLayout {
        x: Theme.s4
        y: Theme.s4
        width: Math.min(640, sv.availableWidth - 2 * Theme.s4)
        spacing: Theme.s2

        Text { text: qsTr("Settings"); color: Theme.text; font.pixelSize: Theme.title; font.family: Theme.fontDisplay; font.weight: Font.DemiBold }
        SectionHeader { text: qsTr("Queue") }
        RowLayout {
            Text { text: qsTr("Files at the same time"); color: Theme.text; Layout.preferredWidth: 220 }
            SpinBox { from: 1; to: 4; value: app.parallel; onValueModified: app.parallel = value; Accessible.name: qsTr("Files at the same time") }
        }
        Text {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Theme.text3
            font.pixelSize: Theme.caption
            text: qsTr("One at a time is usually fastest: each encode already uses every CPU core. Two can help when a GPU encoder (NVENC) is waiting on decoding.")
        }
        RowLayout {
            Text { text: qsTr("Decode video on the GPU"); color: Theme.text; Layout.preferredWidth: 220 }
            BoundComboBox {
                Layout.preferredWidth: 220
                readonly property var v: ["never", "hevc", "always"]
                model: [qsTr("Never"), qsTr("HEVC only"), qsTr("Always")]
                boundIndex: Math.max(0, v.indexOf(app.gpuDecode))
                onActivated: i => app.gpuDecode = v[i]
                Accessible.name: qsTr("Decode video on the GPU")
            }
        }
        Text {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Theme.text3
            font.pixelSize: Theme.caption
            text: qsTr("The graphics card (NVIDIA, AMD or Intel) decodes HEVC as fast as a fast processor or faster, with a fraction of its work. H.264 decodes faster on a fast processor, so HEVC only is the default; Always also takes H.264, AV1 and VP9 off the processor, which helps on a laptop or with several files at the same time.")
        }
        SectionHeader { text: qsTr("Appearance") }
        RowLayout {
            Text { text: qsTr("Theme"); color: Theme.text; Layout.preferredWidth: 220 }
            BoundComboBox {
                Layout.preferredWidth: 220
                readonly property var v: ["system", "light", "dark"]
                model: [qsTr("Follow Windows"), qsTr("Light"), qsTr("Dark")]
                boundIndex: Math.max(0, v.indexOf(app.theme))
                onActivated: i => app.theme = v[i]
                Accessible.name: qsTr("Theme")
            }
        }
        RowLayout {
            Text { text: qsTr("Language"); color: Theme.text; Layout.preferredWidth: 220 }
            BoundComboBox {
                Layout.preferredWidth: 220
                readonly property var v: ["en", "tr"]
                model: ["English", "Türkçe"]
                boundIndex: Math.max(0, v.indexOf(app.language))
                onActivated: i => app.language = v[i]
                Accessible.name: qsTr("Language")
            }
        }
        UpdatesSection { u: updater; busyReason: page.updateBlock }
        SectionHeader { text: qsTr("About") }
        Text {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Theme.text2
            text: qsTr("Reflekt Transcode re-encodes existing files with the same scenes as the Premiere Pro exporter, through the same engine. Free software under the GNU GPL v3. FFmpeg %1.").arg(app.ffmpeg.version || "")
        }
        Item { implicitHeight: Theme.s4 }
    }
    }
}
