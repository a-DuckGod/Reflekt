import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

Item {
    ColumnLayout {
        x: Theme.s4
        y: Theme.s4
        width: Math.min(640, parent.width - 2 * Theme.s4)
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
            font.pixelSize: 11
            text: qsTr("One at a time is usually fastest: each encode already uses every CPU core. Two can help when a GPU encoder (NVENC) is waiting on decoding.")
        }
        RowLayout {
            Text { id: gpuLabel; text: qsTr("Decode video on the GPU"); color: Theme.text; Layout.preferredWidth: 220 }
            ToggleSwitch { checked: app.gpuDecode; onToggled: app.gpuDecode = checked; Accessible.name: gpuLabel.text }
        }
        Text {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Theme.text3
            font.pixelSize: 11
            text: qsTr("H.264, HEVC, AV1 and VP9 decode on the graphics card (NVIDIA, AMD or Intel) and use far less of the processor. It isn't faster on a fast processor and can be a little slower; it helps most beside a GPU encoder, on a laptop, or with several files at the same time. Other formats stay on the processor.")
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
        UpdatesSection { u: updater }
        SectionHeader { text: qsTr("About") }
        Text {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Theme.text2
            text: qsTr("Reflekt Transcode re-encodes existing files with the same scenes as the Premiere Pro exporter, through the same engine. Free software under the GNU GPL v3. FFmpeg %1.").arg(app.ffmpeg.version || "")
        }
    }
}
