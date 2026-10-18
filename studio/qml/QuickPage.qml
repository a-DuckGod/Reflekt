import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// Quick mode: plain-language settings that write a complete scene graph.
// Hand edits in Advanced mode "detach" the graph; nothing is ever thrown away silently.
Item {
    id: page
    property var doc
    readonly property var q: doc ? doc.quick : ({})
    readonly property bool hasQuick: !!doc && !!q.platform
    readonly property bool live: hasQuick && !doc.quickDetached

    property string platform: "youtube"
    property int quality: 80
    property int speed: 30
    property string hdr: "off"
    property bool preferHardware: true
    // Re-read whenever the scene's quick block changes (tab switch, undo, another window).
    onQChanged: {
        platform = q.platform || "youtube"
        quality = q.quality !== undefined ? q.quality : 80
        speed = q.speedVsSize !== undefined ? q.speedVsSize : 30
        hdr = q.hdr || "off"
        preferHardware = q.preferHardware !== undefined ? q.preferHardware : true
    }

    function settings() { return { platform: platform, quality: quality, speedVsSize: speed, hdr: hdr, preferHardware: preferHardware } }
    function changed() { if (live) applyTimer.restart() }
    Timer { id: applyTimer; interval: 350; onTriggered: page.doc.applyQuick(page.settings()) }
    onDocChanged: applyTimer.stop()

    readonly property var platformInfo: ({
        "youtube": qsTr("High-bitrate HEVC 10-bit so YouTube's own re-encode starts from a clean source."),
        "twitch-archive": qsTr("H.264 CBR like a live stream: re-uploadable to Twitch, plays everywhere."),
        "discord": qsTr("720p H.264 with a low bitrate cap so short clips stay under 10 MB."),
        "vertical-shorts": qsTr("Crops 16:9 to 9:16 and scales to 1080×1920 for Shorts, TikTok and Reels."),
        "gameplay-archive": qsTr("Near-transparent HEVC for fast motion, in MKV so an interrupted export still plays."),
        "master-intermediate": qsTr("ProRes with uncompressed audio for finishing, colour and hand-off."),
        "audio-master": qsTr("Lossless FLAC of the sequence mix, no video.")
    })

    ScrollView {
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            width: Math.min(parent.width, 920)
            x: Math.max(0, (parent.width - width) / 2)
            spacing: Theme.s4

            Item { height: Theme.s4 }

            // ---- state banner ----
            Rectangle {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.s6; Layout.rightMargin: Theme.s6
                visible: !!page.doc && !page.live
                radius: Theme.radiusCard
                color: Theme.accentSoft
                implicitHeight: bannerRow.implicitHeight + 24
                RowLayout {
                    id: bannerRow
                    anchors.fill: parent; anchors.margins: 12
                    spacing: Theme.s3
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        color: Theme.text
                        text: page.hasQuick ? qsTr("Custom: this scene was edited in Advanced mode. The settings below are what it was originally built from; re-applying them replaces the graph (you can undo).")
                                            : qsTr("This scene was built in Advanced mode. Choosing Quick settings replaces its graph (you can undo).")
                    }
                    PillButton {
                        kind: "primary"; compact: true
                        text: page.hasQuick ? qsTr("Re-apply Quick settings") : qsTr("Use Quick settings")
                        onClicked: page.doc.applyQuick(page.settings())
                    }
                }
            }

            // ---- platform ----
            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.s6; Layout.rightMargin: Theme.s6
                spacing: Theme.s2
                Text { text: qsTr("Where is this going?"); color: Theme.text; font.pixelSize: Theme.title; font.family: Theme.fontDisplay; font.weight: Font.DemiBold }
                Flow {
                    Layout.fillWidth: true
                    spacing: Theme.s2
                    Repeater {
                        model: studio.quickPlatforms()
                        delegate: Rectangle {
                            id: chip
                            required property string modelData
                            readonly property bool on: page.platform === modelData
                            width: chipText.implicitWidth + 28
                            height: 36
                            radius: Theme.radiusCard
                            color: on ? Theme.accentSoft : chipMouse.containsMouse ? Theme.hover : Theme.surfaceSolid
                            border.width: on ? 2 : 1
                            border.color: on ? Theme.accent : Theme.border
                            activeFocusOnTab: true
                            Keys.onSpacePressed: chipMouse.clicked(null)
                            Text { id: chipText; anchors.centerIn: parent; text: studio.platformNames[chip.modelData]; color: chip.on ? Theme.accent : Theme.text; font.weight: chip.on ? Font.DemiBold : Font.Normal }
                            MouseArea { id: chipMouse; anchors.fill: parent; hoverEnabled: true; onClicked: { page.platform = chip.modelData; page.changed() } }
                            Rectangle { anchors.fill: parent; anchors.margins: -3; radius: Theme.radiusCard + 3; color: "transparent"; border.width: 2; border.color: Theme.accent; visible: chip.activeFocus }
                            Accessible.role: Accessible.RadioButton
                            Accessible.name: studio.platformNames[modelData]
                            Accessible.checked: on
                        }
                    }
                }
                Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text2; text: page.platformInfo[page.platform] || "" }
            }

            // ---- sliders ----
            Card {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.s6; Layout.rightMargin: Theme.s6
                ColumnLayout {
                    width: parent.width
                    spacing: Theme.s4
                    LabeledSlider {
                        Layout.fillWidth: true
                        label: qsTr("Quality")
                        value: page.quality
                        valueText: page.quality >= 90 ? qsTr("Visually lossless") : page.quality >= 70 ? qsTr("High") : page.quality >= 40 ? qsTr("Balanced") : qsTr("Small")
                        leftText: qsTr("Smaller file")
                        rightText: qsTr("Visually lossless")
                        onMoved: { page.quality = Math.round(value); page.changed() }
                        enabled: page.platform !== "audio-master"
                    }
                    LabeledSlider {
                        Layout.fillWidth: true
                        label: qsTr("Speed vs size")
                        value: page.speed
                        valueText: page.speed < 30 ? qsTr("Fast export") : page.speed > 70 ? qsTr("Smallest file") : qsTr("Balanced")
                        leftText: qsTr("Fastest export")
                        rightText: qsTr("Smallest file")
                        onMoved: { page.speed = Math.round(value); page.changed() }
                        enabled: page.platform !== "audio-master" && page.platform !== "master-intermediate"
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.s3
                        Text { text: qsTr("HDR"); color: Theme.text; font.weight: Font.DemiBold; Layout.preferredWidth: 110 }
                        Repeater {
                            model: [{ v: "off", t: qsTr("Off (SDR)") }, { v: "pq", t: qsTr("HDR10 (PQ)") }, { v: "hlg", t: qsTr("HLG") }]
                            delegate: PillButton {
                                required property var modelData
                                compact: true
                                kind: page.hdr === modelData.v ? "primary" : "secondary"
                                text: modelData.t
                                enabled: page.platform !== "audio-master" && page.platform !== "master-intermediate"
                                onClicked: { page.hdr = modelData.v; page.changed() }
                            }
                        }
                        Item { Layout.fillWidth: true }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Text { text: qsTr("Use the GPU"); color: Theme.text; font.weight: Font.DemiBold; Layout.preferredWidth: 110 }
                        Switch {
                            checked: page.preferHardware
                            onToggled: { page.preferHardware = checked; page.changed() }
                            Accessible.name: qsTr("Use the GPU")
                        }
                        Repeater {
                            model: studio.hardwareSummary
                            delegate: Chip { required property string modelData; text: modelData; tone: modelData.indexOf("–") >= 0 ? Theme.text3 : Theme.ok }
                        }
                        Item { Layout.fillWidth: true }
                    }
                }
            }

            // ---- result ----
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.s6; Layout.rightMargin: Theme.s6
                spacing: Theme.s4
                Card {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    Layout.alignment: Qt.AlignTop
                    ColumnLayout {
                        width: parent.width
                        spacing: 4
                        Text { text: qsTr("Estimated size"); color: Theme.text2; font.pixelSize: Theme.caption }
                        Text {
                            readonly property var e: page.doc ? page.doc.estimate : ({})
                            text: e.mbPerMinute ? qsTr("≈ %1 MB per minute").arg(e.mbPerMinute.toFixed(e.mbPerMinute < 10 ? 1 : 0)) : qsTr("–")
                            color: Theme.text; font.pixelSize: Theme.display; font.family: Theme.fontDisplay; font.weight: Font.DemiBold
                        }
                        Text {
                            readonly property var e: page.doc ? page.doc.estimate : ({})
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            visible: !!e.mbPerMinute
                            color: Theme.text2; font.pixelSize: Theme.caption
                            text: e.mbPerMinute ? qsTr("Range %1–%2 MB/min depending on content · %3").arg(e.low.toFixed(0)).arg(e.high.toFixed(0)).arg(e.basis) : ""
                        }
                    }
                }
                Card {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    Layout.alignment: Qt.AlignTop
                    ColumnLayout {
                        width: parent.width
                        spacing: 4
                        Text { text: qsTr("Result"); color: Theme.text2; font.pixelSize: Theme.caption }
                        Text { Layout.fillWidth: true; wrapMode: Text.Wrap; text: page.doc ? page.doc.summary : ""; color: Theme.text; font.weight: Font.DemiBold }
                        Flow {
                            Layout.fillWidth: true
                            spacing: 6
                            Chip { visible: !!page.doc && page.doc.errorCount === 0; text: qsTr("Ready"); glyph: "✓"; tone: Theme.ok; filled: true }
                            Chip { visible: !!page.doc && page.doc.errorCount > 0; text: qsTr("%n error(s)", "", page.doc ? page.doc.errorCount : 0); glyph: "✖"; tone: Theme.err; filled: true }
                            Chip { visible: !!page.doc && page.doc.warningCount > 0; text: qsTr("%n warning(s)", "", page.doc ? page.doc.warningCount : 0); glyph: "⚠"; tone: Theme.warn; filled: true }
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.s6; Layout.rightMargin: Theme.s6
                visible: !!page.doc && page.doc.quickNotes.length > 0
                SectionHeader { text: qsTr("Choices made for this machine") }
                Repeater {
                    model: page.doc ? page.doc.quickNotes : []
                    delegate: Text { required property string modelData; text: "• " + modelData; color: Theme.text2; wrapMode: Text.Wrap; Layout.fillWidth: true }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.s6; Layout.rightMargin: Theme.s6
                visible: !!page.doc && page.doc.findings.length > 0
                SectionHeader { text: qsTr("Checks") }
                Repeater {
                    model: page.doc ? page.doc.findings : []
                    delegate: RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: Theme.s2
                        Chip { text: modelData.severity; tone: Theme.severityColor(modelData.severity); filled: true }
                        Text { Layout.fillWidth: true; wrapMode: Text.Wrap; text: modelData.message; color: Theme.text }
                    }
                }
            }
            Item { height: Theme.s6 }
        }
    }
}
