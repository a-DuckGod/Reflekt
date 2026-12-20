import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// A preset's detail settings, one row each: video format, size, frame rate, bitrate, file type,
// HDR, GPU and audio. Shared by the Quick page ("More options") and the assistant's draft.
// It only shows `s` and reports changes with edit(key, value); the owner keeps the state.
ColumnLayout {
    id: opts
    property var s: ({})
    property int labelWidth: 120
    signal edit(string key, var value)

    readonly property bool video: s.platform !== "audio-master"
    readonly property bool tuning: video && s.platform !== "master-intermediate"
    readonly property string codec: s.codec || "auto"
    readonly property int videoMbps: s.videoMbps || 0
    // The size limit in effect: unset (-1, null) means the platform's default, 10 MB for Discord.
    readonly property int targetMB: s.targetSizeMB === undefined || s.targetSizeMB === null || s.targetSizeMB < 0
                                    ? (s.platform === "discord" ? 10 : 0) : s.targetSizeMB
    // The File size row's ready-made sizes; any other size shows as Custom, with a box to type it.
    readonly property var sizeChoices: [0, 10, 25, 50, 100, 500]
    property bool customSize: false  // Custom picked: keep the box open even on a ready-made size
    readonly property bool sizeIsCustom: (customSize && targetMB > 0) || sizeChoices.indexOf(targetMB) < 0
    // Which scene or draft these options belong to: Custom closes again for another one.
    property var owner
    onOwnerChanged: customSize = false
    // The box keeps its own value once typed in: follow changes made elsewhere (a chip, undo).
    onTargetMBChanged: customMB.value = Math.max(1, targetMB)
    readonly property string audio: s.audio || "auto"
    readonly property string loudness: s.loudness || "off"
    spacing: Theme.s3

    // One labelled row: the label, the control, and a short hint that wraps.
    component OptionRow: RowLayout {
        id: row
        property string label
        property string hint
        default property alias content: slot.data
        Layout.fillWidth: true
        spacing: Theme.s3
        Text { text: row.label; color: Theme.text; font.weight: Font.DemiBold; Layout.preferredWidth: opts.labelWidth; Layout.alignment: Qt.AlignVCenter; elide: Text.ElideRight }
        RowLayout { id: slot; spacing: Theme.s2 }
        Text { Layout.fillWidth: true; visible: row.hint !== ""; text: row.hint; wrapMode: Text.Wrap; color: Theme.text3; font.pixelSize: Theme.caption }
        Item { Layout.fillWidth: true; visible: row.hint === "" }
    }

    OptionRow {
        visible: opts.video
        label: qsTr("Video format")
        hint: opts.codec === "h264" ? qsTr("Plays everywhere.")
            : opts.codec === "hevc" ? qsTr("Same quality in about half the size.")
            : opts.codec === "av1" ? qsTr("Smallest files; slower to make.")
            : opts.codec === "prores" ? qsTr("Huge files for editing.")
            : qsTr("What this destination usually uses.")
        SegmentedControl {
            compact: true
            options: [{ value: "auto", text: qsTr("Auto") }, { value: "h264", text: "H.264" }, { value: "hevc", text: "HEVC" },
                      { value: "av1", text: "AV1" }, { value: "prores", text: "ProRes" }]
            current: opts.codec
            onPicked: value => opts.edit("codec", value)
            Accessible.name: qsTr("Video format")
        }
    }
    OptionRow {
        visible: opts.video
        label: qsTr("Resolution")
        SegmentedControl {
            compact: true
            // SegmentedControl works in strings
            options: [{ value: "0", text: qsTr("Auto") }, { value: "2160", text: "4K" }, { value: "1440", text: "1440p" },
                      { value: "1080", text: "1080p" }, { value: "720", text: "720p" }, { value: "480", text: "480p" }]
            current: String(opts.s.resolution || 0)
            onPicked: value => opts.edit("resolution", parseInt(value))
            Accessible.name: qsTr("Resolution")
        }
    }
    OptionRow {
        visible: opts.video
        label: qsTr("Frame rate")
        hint: (opts.s.fps || 0) === 0 ? qsTr("Same as the sequence.") : ""
        SegmentedControl {
            compact: true
            options: [{ value: "0", text: qsTr("Auto") }, { value: "24", text: "24" }, { value: "25", text: "25" },
                      { value: "30", text: "30" }, { value: "50", text: "50" }, { value: "60", text: "60" }]
            current: String(opts.s.fps || 0)
            onPicked: value => opts.edit("fps", parseInt(value))
            Accessible.name: qsTr("Frame rate")
        }
    }
    OptionRow {
        visible: opts.tuning && opts.codec !== "prores"
        label: qsTr("File size")
        // With the Custom box open the row is full: the box's tooltip says it instead.
        hint: opts.sizeIsCustom ? "" : opts.targetMB > 0 ? qsTr("A ceiling: the file stays under this size, audio included.")
            : s.platform === "discord" ? qsTr("Discord's free upload limit is 10 MB.") : qsTr("No limit; size follows the settings above.")
        SegmentedControl {
            compact: true
            options: [{ value: "0", text: qsTr("No limit") }, { value: "10", text: qsTr("%1 MB").arg(10) }, { value: "25", text: qsTr("%1 MB").arg(25) },
                      { value: "50", text: qsTr("%1 MB").arg(50) }, { value: "100", text: qsTr("%1 MB").arg(100) }, { value: "500", text: qsTr("%1 MB").arg(500) },
                      { value: "custom", text: qsTr("Custom") }]
            current: opts.sizeIsCustom ? "custom" : String(opts.targetMB)
            onPicked: value => {
                opts.customSize = value === "custom"
                // Custom starts from the size in effect, or 200 MB when there was no limit.
                if (value === "custom") { if (opts.targetMB <= 0) opts.edit("targetSizeMB", 200) }
                else opts.edit("targetSizeMB", parseInt(value))
            }
            Accessible.name: qsTr("Largest file size")
        }
        SpinBox {
            id: customMB
            visible: opts.sizeIsCustom
            from: 1; to: 4000  // Quick presets stop at 4,000 MB (QuickGen)
            value: Math.max(1, opts.targetMB)
            editable: true
            implicitWidth: 130
            textFromValue: (v, locale) => qsTr("%1 MB").arg(v)
            valueFromText: (text, locale) => { const n = parseInt(String(text).replace(/[^0-9]/g, "")); return n > 0 ? Math.min(n, 4000) : customMB.value }
            validator: RegularExpressionValidator { regularExpression: /\s*\d{1,4}\s*(MB)?\s*/i }
            onValueModified: opts.edit("targetSizeMB", value)
            ToolTip.visible: hovered
            ToolTip.delay: 500
            ToolTip.text: qsTr("A ceiling: the file stays under this size, audio included.")
            Accessible.name: qsTr("Largest file size in megabytes")
        }
    }
    OptionRow {
        visible: opts.tuning && opts.codec !== "prores" && opts.targetMB === 0
        label: qsTr("Bitrate")
        hint: opts.videoMbps > 0 ? qsTr("Predictable size: about %1 MB per minute of video.").arg(Math.round(opts.videoMbps * 7.5))
                                 : qsTr("Size follows the Quality slider.")
        SegmentedControl {
            compact: true
            options: [{ value: "quality", text: qsTr("By quality") }, { value: "fixed", text: qsTr("Fixed") }]
            current: opts.videoMbps > 0 ? "fixed" : "quality"
            onPicked: value => opts.edit("videoMbps", value === "fixed" ? 12 : 0)
            Accessible.name: qsTr("Bitrate")
        }
        SpinBox {
            visible: opts.videoMbps > 0
            from: 1; to: 200
            value: Math.max(1, opts.videoMbps)
            editable: true
            implicitWidth: 120
            textFromValue: (v, locale) => qsTr("%1 Mb/s").arg(v)
            valueFromText: (text, locale) => parseInt(text) || 1
            onValueModified: opts.edit("videoMbps", value)
            Accessible.name: qsTr("Video bitrate in megabits per second")
        }
    }
    OptionRow {
        visible: opts.video
        label: qsTr("File type")
        hint: (opts.s.container || "auto") === "mkv" ? qsTr("Still plays if an export stops halfway.")
            : (opts.s.container || "auto") === "mov" ? qsTr("For Apple apps and editing.")
            : (opts.s.container || "auto") === "mp4" ? qsTr("Plays everywhere.") : ""
        SegmentedControl {
            compact: true
            options: [{ value: "auto", text: qsTr("Auto") }, { value: "mp4", text: "MP4" }, { value: "mkv", text: "MKV" }, { value: "mov", text: "MOV" }]
            current: opts.s.container || "auto"
            onPicked: value => opts.edit("container", value)
            Accessible.name: qsTr("File type")
        }
    }
    OptionRow {
        visible: opts.video
        label: qsTr("HDR")
        SegmentedControl {
            compact: true
            options: [{ value: "off", text: qsTr("Off (SDR)") }, { value: "pq", text: qsTr("HDR10 (PQ)") }, { value: "hlg", text: qsTr("HLG") }]
            current: opts.s.hdr || "off"
            onPicked: value => opts.edit("hdr", value)
            Accessible.name: qsTr("HDR")
        }
    }
    OptionRow {
        visible: opts.video && opts.codec !== "prores"
        label: qsTr("Use the GPU")
        ToggleSwitch {
            checked: opts.s.preferHardware !== false
            onToggled: opts.edit("preferHardware", checked)
            Accessible.name: qsTr("Use the GPU")
        }
        Repeater {
            model: studio.hardwareSummary
            delegate: Chip { required property string modelData; text: modelData; tone: modelData.indexOf("–") >= 0 ? Theme.text3 : Theme.ok }
        }
    }
    OptionRow {
        label: qsTr("Audio")
        hint: !opts.tuning ? qsTr("Always lossless for this destination.")
            : opts.audio === "auto" ? qsTr("What this destination usually needs.")
            : opts.audio === "standard" ? qsTr("AAC 160 kb/s: fine for speech.")
            : opts.audio === "high" ? qsTr("AAC 320 kb/s: great for music.")
            : qsTr("No loss at all; makes the file bigger.")
        SegmentedControl {
            compact: true
            options: [{ value: "auto", text: qsTr("Auto") }, { value: "standard", text: qsTr("Standard") },
                      { value: "high", text: qsTr("High") }, { value: "lossless", text: qsTr("Lossless") }]
            current: opts.tuning ? opts.audio : "lossless"
            enabled: opts.tuning
            onPicked: value => opts.edit("audio", value)
            Accessible.name: qsTr("Audio quality")
        }
    }
    OptionRow {
        visible: opts.s.platform !== "master-intermediate"
        label: qsTr("Loudness")
        hint: opts.loudness === "youtube" ? qsTr("Evens out to −14 LUFS, the level YouTube and Spotify play at.")
            : opts.loudness === "podcast" ? qsTr("Evens out to −16 LUFS, the usual level for podcasts and voice.")
            : opts.loudness === "broadcast" ? qsTr("Evens out to −23 LUFS (EBU R128), for TV.")
            : qsTr("Keeps the mix as it is.")
        SegmentedControl {
            compact: true
            options: [{ value: "off", text: qsTr("As mixed") }, { value: "youtube", text: qsTr("YouTube") },
                      { value: "podcast", text: qsTr("Podcast") }, { value: "broadcast", text: qsTr("TV") }]
            current: opts.loudness
            onPicked: value => opts.edit("loudness", value)
            Accessible.name: qsTr("Loudness")
        }
    }

    // One line for a collapsed "More options": what's set in there, so nothing is hidden by surprise.
    function summary() {
        const parts = []
        if (video) {
            if (codec !== "auto") parts.push(codec === "h264" ? "H.264" : codec === "hevc" ? "HEVC" : codec === "av1" ? "AV1" : "ProRes")
            if (s.resolution) parts.push(s.resolution === 2160 ? "4K" : s.resolution + "p")
            if (s.fps) parts.push(qsTr("%1 fps").arg(s.fps))
            if (targetMB > 0 && codec !== "prores") parts.push(qsTr("at most %1 MB").arg(targetMB))
            else if (videoMbps > 0 && codec !== "prores") parts.push(qsTr("%1 Mb/s").arg(videoMbps))
            if ((s.container || "auto") !== "auto") parts.push(s.container.toUpperCase())
            parts.push((s.hdr || "off") === "off" ? qsTr("SDR") : s.hdr === "pq" ? qsTr("HDR10") : qsTr("HLG"))
            if (codec !== "prores") parts.push(s.preferHardware !== false ? qsTr("graphics card") : qsTr("processor"))
        }
        parts.push(!tuning ? qsTr("lossless audio") : audio === "auto" ? qsTr("usual audio") : audio === "standard" ? qsTr("standard audio")
                   : audio === "high" ? qsTr("high-quality audio") : qsTr("lossless audio"))
        if (loudness !== "off" && s.platform !== "master-intermediate")
            parts.push(qsTr("%1 LUFS").arg(loudness === "youtube" ? "−14" : loudness === "podcast" ? "−16" : "−23"))
        return parts.join(" · ")
    }
}
