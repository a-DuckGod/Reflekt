import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// Scene Test: run the real engine on the open scene with synthetic frames,
// with host-like inputs chosen here, and read the phase-tagged log.
Item {
    id: page
    property var doc
    readonly property var t: studio.sceneTest

    function phaseColor(p) {
        switch (p) {
        case "PRE-INIT": case "INIT": return Theme.text2
        case "PRE-OPEN": case "OPEN": return Theme.video
        case "ENCODE": return Theme.audio
        default: return Theme.data
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: Theme.s4
        spacing: Theme.s4

        // ---------- form ----------
        ScrollView {
            id: formScroll
            Layout.preferredWidth: 300
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                width: formScroll.availableWidth
                spacing: Theme.s2
                Text { text: qsTr("Scene Test"); color: Theme.text; font.pixelSize: Theme.title; font.family: Theme.fontDisplay; font.weight: Font.DemiBold }
                Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text2; text: qsTr("Runs the real engine on \"%1\" with generated frames, so you can check a scene without Premiere.").arg(page.doc ? page.doc.name : "–") }

                SectionHeader { text: qsTr("Video the host sends") }
                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: Theme.s2
                    Text { text: qsTr("Width"); color: Theme.text2 }
                    Text { text: qsTr("Height"); color: Theme.text2 }
                    SpinBox { Layout.fillWidth: true; from: 16; to: 8192; stepSize: 2; editable: true; value: page.t.width; onValueModified: page.t.width = value; Accessible.name: qsTr("Width") }
                    SpinBox { Layout.fillWidth: true; from: 16; to: 8192; stepSize: 2; editable: true; value: page.t.height; onValueModified: page.t.height = value; Accessible.name: qsTr("Height") }
                }
                BoundComboBox {
                    id: fpsBox
                    Layout.fillWidth: true
                    readonly property var rates: [[24000, 1001, "23.976"], [24, 1, "24"], [25, 1, "25"], [30000, 1001, "29.97"], [30, 1, "30"], [50, 1, "50"], [60000, 1001, "59.94"], [60, 1, "60"], [120, 1, "120"]]
                    model: rates.map(r => r[2] + " fps")
                    boundIndex: Math.max(0, rates.findIndex(r => r[0] === page.t.fpsNum && r[1] === page.t.fpsDen))
                    onActivated: i => { page.t.fpsNum = rates[i][0]; page.t.fpsDen = rates[i][1] }
                    Accessible.name: qsTr("Frame rate")
                }
                BoundComboBox {
                    Layout.fillWidth: true
                    readonly property var v: ["bgra8", "bgra16", "bgra32f", "vuya8", "yuv420p", "yuv420p10", "p010"]
                    readonly property var names: [qsTr("BGRA 8-bit (Premiere SDR)"), qsTr("BGRA 16-bit"), qsTr("BGRA 32-bit float (HDR)"), "VUYA 8-bit", "YUV 4:2:0 8-bit", "YUV 4:2:0 10-bit", "P010"]
                    model: names
                    boundIndex: Math.max(0, v.indexOf(page.t.pixelFormat))
                    onActivated: i => page.t.pixelFormat = v[i]
                    Accessible.name: qsTr("Pixel format")
                }
                BoundComboBox {
                    Layout.fillWidth: true
                    readonly property var v: ["progressive", "tff", "bff"]
                    model: [qsTr("Progressive"), qsTr("Interlaced, top field first"), qsTr("Interlaced, bottom field first")]
                    boundIndex: Math.max(0, v.indexOf(page.t.fieldOrder))
                    onActivated: i => page.t.fieldOrder = v[i]
                    Accessible.name: qsTr("Field order")
                }
                BoundComboBox {
                    Layout.fillWidth: true
                    readonly property var v: ["auto", "bt709", "smpte2084", "arib-std-b67"]
                    model: [qsTr("Transfer: as the scene says"), "BT.709 (SDR)", "PQ (HDR10)", "HLG"]
                    boundIndex: Math.max(0, v.indexOf(page.t.transfer))
                    onActivated: i => page.t.transfer = v[i]
                    Accessible.name: qsTr("Transfer")
                }

                SectionHeader { text: qsTr("Audio the host sends") }
                BoundComboBox {
                    Layout.fillWidth: true
                    readonly property var v: ["none", "mono", "stereo", "5.1"]
                    model: [qsTr("No audio"), qsTr("Mono"), qsTr("Stereo"), "5.1"]
                    boundIndex: Math.max(0, v.indexOf(page.t.audioLayout))
                    onActivated: i => page.t.audioLayout = v[i]
                    Accessible.name: qsTr("Audio layout")
                }
                BoundComboBox {
                    Layout.fillWidth: true
                    readonly property var v: [44100, 48000, 96000]
                    model: v.map(r => r + " Hz")
                    boundIndex: Math.max(0, v.indexOf(page.t.sampleRate))
                    onActivated: i => page.t.sampleRate = v[i]
                    Accessible.name: qsTr("Sample rate")
                }

                SectionHeader { text: qsTr("Run") }
                LabeledSlider {
                    Layout.fillWidth: true
                    label: qsTr("Length")
                    from: 30; to: 1800; stepSize: 30
                    value: page.t.frames
                    valueText: qsTr("%1 frames").arg(Math.round(value))
                    onMoved: page.t.frames = Math.round(value)
                }
                RowLayout {
                    Layout.fillWidth: true
                    Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text; text: qsTr("Discard output (measure speed only)") }
                    ToggleSwitch { checked: page.t.nullOutput; onToggled: page.t.nullOutput = checked; Accessible.name: qsTr("Discard output") }
                }
                Text { visible: !page.t.nullOutput; Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text3; font.pixelSize: Theme.caption; text: qsTr("Files go to Videos › Reflekt Scene Test.") }
                RowLayout {
                    Layout.fillWidth: true
                    PillButton {
                        Layout.fillWidth: true
                        kind: "primary"
                        text: page.t.running ? qsTr("Running…") : qsTr("Run test (F5)")
                        enabled: !!page.doc && !page.t.running
                        onClicked: page.t.run(page.doc.document)
                    }
                    PillButton { visible: page.t.running; text: qsTr("Cancel"); onClicked: page.t.cancel() }
                }
            }
        }

        // ---------- results ----------
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.s2

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.s2
                Chip {
                    visible: page.t.result !== "" || page.t.running
                    text: page.t.running ? qsTr("running") : page.t.success ? qsTr("passed") : qsTr("failed")
                    icon: page.t.running ? "" : page.t.success ? "ok" : "error"
                    tone: page.t.running ? Theme.accentText : page.t.success ? Theme.ok : Theme.err
                    filled: true
                }
                Text { text: qsTr("%1 frames · %2 fps").arg(page.t.framesDone).arg(page.t.fps.toFixed(1)); color: Theme.text2; visible: page.t.framesDone > 0 }
                Item { Layout.fillWidth: true }
                PillButton { compact: true; kind: "ghost"; text: qsTr("Copy log"); enabled: page.t.log.length > 0; onClicked: { studio.copyText(page.t.logText()); studio.showToast(qsTr("Log copied")) } }
                PillButton { compact: true; kind: "ghost"; text: qsTr("Clear"); enabled: page.t.log.length > 0 && !page.t.running; onClicked: page.t.clearLog() }
                PillButton { compact: true; kind: "ghost"; text: qsTr("Log folder"); onClicked: studio.openLogFolder() }
                PillButton { compact: true; kind: "ghost"; visible: page.t.outputPath !== "" && !page.t.nullOutput; text: qsTr("Show file"); onClicked: studio.openFolder(page.t.outputPath) }
            }
            Text { visible: page.t.result !== ""; Layout.fillWidth: true; wrapMode: Text.Wrap; color: page.t.success ? Theme.text : Theme.err; text: page.t.result }

            Rectangle {
                visible: page.t.filtergraph !== ""
                Layout.fillWidth: true
                implicitHeight: fg.implicitHeight + 16
                radius: Theme.radiusControl
                color: Theme.surfaceSolid
                border.width: 1
                border.color: Theme.border
                Text { id: fg; x: 8; y: 8; width: parent.width - 16; wrapMode: Text.WrapAnywhere; color: Theme.text2; font.family: Theme.mono; font.pixelSize: Theme.caption; text: qsTr("Filter graph: %1").arg(page.t.filtergraph) }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                radius: Theme.radiusCard
                color: Theme.canvas
                border.width: 1
                border.color: Theme.border
                ListView {
                    id: logView
                    anchors.fill: parent
                    anchors.margins: Theme.s2
                    clip: true
                    model: page.t.log
                    ScrollBar.vertical: ScrollBar { }
                    onCountChanged: positionViewAtEnd()
                    Accessible.role: Accessible.List
                    Accessible.name: qsTr("Scene Test log")
                    delegate: RowLayout {
                        required property var modelData
                        width: ListView.view.width
                        spacing: Theme.s2
                        Text { text: modelData.time; color: Theme.text3; font.family: Theme.mono; font.pixelSize: Theme.caption }
                        Text { text: modelData.phase; color: page.phaseColor(modelData.phase); font.family: Theme.mono; font.pixelSize: Theme.caption; Layout.preferredWidth: 70 }
                        Text {
                            Layout.fillWidth: true
                            text: modelData.text
                            wrapMode: Text.WrapAnywhere
                            font.family: Theme.mono
                            font.pixelSize: Theme.caption
                            color: modelData.level === "ERROR" ? Theme.err : modelData.level === "WARN" ? Theme.warn : Theme.text
                        }
                    }
                }
                Text {
                    anchors.centerIn: parent
                    visible: page.t.log.length === 0
                    color: Theme.text3
                    text: qsTr("Run a test to see the engine's log here.")
                }
            }
        }
    }
}
