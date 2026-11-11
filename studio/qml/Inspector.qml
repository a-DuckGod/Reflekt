import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Reflekt.Ui

// Right-hand inspector. No node selected: scene properties, checks and JSON.
// A node selected: a typed form for that node (never a modal dialog).
Rectangle {
    id: insp
    property var doc
    property string nodeId: ""
    signal clearSelection()
    color: Theme.surface

    readonly property var n: { const dep = doc ? doc.nodes : null; return doc && nodeId !== "" ? doc.node(nodeId) : null }
    readonly property var d: n ? n.data : ({})
    function set(key, value) { insp.doc.setNodeField(insp.n.id, key, value) }
    function sub(group, key, value) { insp.doc.setNodeSub(insp.n.id, group, key, value) }
    function g(key) { return d.global && d.global[key] !== undefined ? String(d.global[key]) : "" }
    function opt(key) { return d.options && d.options[key] !== undefined ? String(d.options[key]) : "" }

    // ---- small inline building blocks ----
    component LText: ColumnLayout {
        id: lt
        property string label
        property string value
        property string placeholder
        property string help
        property bool mono: false
        signal commit(string v)
        Layout.fillWidth: true
        spacing: 2
        Text { text: lt.label; color: Theme.text2; font.pixelSize: Theme.caption }
        TextField {
            Layout.fillWidth: true
            text: lt.value
            placeholderText: lt.placeholder
            font.family: lt.mono ? Theme.mono : Theme.fontFamily
            onEditingFinished: if (text !== lt.value) lt.commit(text)
            Accessible.name: lt.label
        }
        Text { visible: lt.help !== ""; text: lt.help; color: Theme.text3; font.pixelSize: 11; wrapMode: Text.Wrap; Layout.fillWidth: true }
    }
    component LCombo: ColumnLayout {
        id: lc
        property string label
        property var items: []        // [{v, t}]
        property string value
        signal commit(string v)
        Layout.fillWidth: true
        spacing: 2
        Text { text: lc.label; color: Theme.text2; font.pixelSize: Theme.caption }
        BoundComboBox {
            Layout.fillWidth: true
            model: lc.items.map(i => i.t)
            boundIndex: Math.max(0, lc.items.findIndex(i => i.v === lc.value))
            onActivated: index => lc.commit(lc.items[index].v)
            Accessible.name: lc.label
        }
    }
    // Where output goes ("network" URL, "file" name pattern, "attachment" path) must be approved
    // on this PC, like post-process commands. What the user types or picks is theirs: approve it
    // right away (a file name inside the export folder needs nothing and records nothing).
    function setApproved(key, kind, v) {
        insp.set(key, v)
        if (v) insp.doc.setDestinationTrusted(kind, v, true)
    }
    function approved(kind, v) { const dep = insp.doc.nodes; return insp.doc.isDestinationTrusted(kind, v) }
    component ApprovalCard: Rectangle {
        id: ac
        property string destKind
        property string value
        property string message
        Layout.fillWidth: true
        implicitHeight: acCol.implicitHeight + 16
        radius: Theme.radiusControl
        color: Qt.rgba(Theme.warn.r, Theme.warn.g, Theme.warn.b, 0.10)
        border.width: 1
        border.color: Qt.rgba(Theme.warn.r, Theme.warn.g, Theme.warn.b, 0.4)
        ColumnLayout {
            id: acCol
            x: 8; y: 8
            width: parent.width - 16
            spacing: Theme.s1
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text; text: ac.message }
            Text { Layout.fillWidth: true; wrapMode: Text.WrapAnywhere; color: Theme.text2; font.family: Theme.mono; font.pixelSize: 11; text: ac.value }
            PillButton { compact: true; kind: "primary"; text: qsTr("Approve"); onClicked: insp.doc.setDestinationTrusted(ac.destKind, ac.value, true) }
        }
    }
    component LSwitch: RowLayout {
        id: lsw
        property string label
        property bool checked
        signal commit(bool v)
        Layout.fillWidth: true
        Text { text: lsw.label; color: Theme.text; Layout.fillWidth: true; wrapMode: Text.Wrap }
        Switch { checked: lsw.checked; onToggled: lsw.commit(checked); Accessible.name: lsw.label }
    }

    readonly property var autoItem: [{ v: "auto", t: qsTr("Auto (from host)") }]
    readonly property var rangeItems: autoItem.concat([{ v: "tv", t: qsTr("Limited (TV)") }, { v: "pc", t: qsTr("Full (PC)") }])
    readonly property var spaceItems: autoItem.concat([{ v: "bt709", t: "BT.709" }, { v: "bt2020nc", t: "BT.2020 NCL" }, { v: "smpte170m", t: "BT.601 (SMPTE 170M)" }])
    readonly property var primItems: autoItem.concat([{ v: "bt709", t: "BT.709" }, { v: "bt2020", t: "BT.2020" }, { v: "smpte432", t: "Display P3" }])
    readonly property var trcItems: autoItem.concat([{ v: "bt709", t: "BT.709 (SDR)" }, { v: "smpte2084", t: "PQ / ST 2084 (HDR10)" }, { v: "arib-std-b67", t: "HLG" }, { v: "iec61966-2-1", t: "sRGB" }])

    onNodeIdChanged: scroll.contentItem.contentY = 0  // each node's form starts at the top

    ScrollView {
        id: scroll
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true
        ColumnLayout {
            width: scroll.availableWidth - 2 * Theme.s4
            x: Theme.s4
            spacing: Theme.s2

            Item { height: Theme.s3 }

            // ---------------- header ----------------
            RowLayout {
                Layout.fillWidth: true
                Rectangle { visible: !!insp.n; width: 4; height: 22; radius: 2; color: insp.n ? Theme.mediaColor(insp.n.media) : "transparent" }
                Text {
                    Layout.fillWidth: true
                    text: insp.n ? insp.n.title : qsTr("Scene")
                    color: Theme.text
                    font.pixelSize: Theme.title
                    font.family: Theme.fontDisplay
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }
                PillButton { visible: !!insp.n; compact: true; kind: "ghost"; text: qsTr("Close"); onClicked: insp.clearSelection() }
            }
            Text { visible: !!insp.n; text: insp.n ? insp.n.type : ""; color: Theme.text3; font.family: Theme.mono; font.pixelSize: 11 }

            // ---------------- scene (nothing selected) ----------------
            ColumnLayout {
                visible: !insp.n && !!insp.doc
                Layout.fillWidth: true
                spacing: Theme.s2
                LText { label: qsTr("Name"); value: insp.doc ? insp.doc.name : ""; onCommit: v => insp.doc.name = v }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text { text: qsTr("Description (shown as the tooltip in Premiere's list and the library)"); color: Theme.text2; font.pixelSize: Theme.caption; wrapMode: Text.Wrap; Layout.fillWidth: true }
                    TextArea {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.max(90, contentHeight + topPadding + bottomPadding)  // grows with the text; the inspector scrolls
                        wrapMode: TextEdit.Wrap
                        text: insp.doc ? insp.doc.description : ""
                        onEditingFinished: if (insp.doc && text !== insp.doc.description) insp.doc.description = text
                        Accessible.name: qsTr("Description")
                        // Tab moves on (no keyboard trap, no stray tab characters in the description).
                        Keys.onTabPressed: e => { nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason); e.accepted = true }
                        Keys.onBacktabPressed: e => { nextItemInFocusChain(false).forceActiveFocus(Qt.BacktabFocusReason); e.accepted = true }
                        background: Rectangle { radius: Theme.radiusControl; color: Theme.surfaceSolid; border.width: 1; border.color: Theme.border }
                    }
                }
                SectionHeader { text: qsTr("Checks") }
                Text { visible: !!insp.doc && insp.doc.findings.length === 0; text: "✓ " + qsTr("No problems found"); color: Theme.ok }
                Repeater {
                    model: insp.doc ? insp.doc.findings : []
                    delegate: ColumnLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 2
                        RowLayout {
                            Layout.fillWidth: true
                            Chip { text: modelData.severity; tone: Theme.severityColor(modelData.severity); filled: true }
                            Text { text: modelData.nodeId; color: Theme.text3; font.family: Theme.mono; font.pixelSize: 11; Layout.fillWidth: true }
                        }
                        Text { Layout.fillWidth: true; wrapMode: Text.Wrap; text: modelData.message; color: Theme.text }
                        PillButton {
                            visible: modelData.overridable && !modelData.overridden
                            compact: true
                            text: qsTr("Allow anyway")
                            onClicked: insp.doc.allowFinding(modelData.code, modelData.nodeId)
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("For valid edge cases (e.g. ProRes in MXF). The export still fails if the container really can't hold it.")
                        }
                    }
                }
                SectionHeader { text: qsTr("Estimated size") }
                Text {
                    readonly property var e: insp.doc ? insp.doc.estimate : ({})
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: Theme.text
                    text: e.mbPerMinute ? qsTr("≈ %1 MB/min (%2–%3) · video %4 Mb/s · audio %5 kb/s\n%6").arg(e.mbPerMinute.toFixed(0)).arg(e.low.toFixed(0)).arg(e.high.toFixed(0)).arg(e.videoMbps.toFixed(1)).arg(e.audioKbps.toFixed(0)).arg(e.basis) : qsTr("–")
                }
                SectionHeader { text: qsTr("Scene JSON") }
                RowLayout {
                    PillButton { compact: true; text: qsTr("Copy JSON"); onClicked: studio.copyText(insp.doc.json) }
                }
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: Math.min(jsonText.implicitHeight + 16, 420)
                    radius: Theme.radiusControl
                    color: Theme.canvas
                    clip: true
                    Text { id: jsonText; x: 8; y: 8; width: parent.width - 16; text: insp.doc ? insp.doc.json : ""; color: Theme.text2; font.family: Theme.mono; font.pixelSize: 11; wrapMode: Text.WrapAnywhere }
                }
            }

            // ---------------- common node fields ----------------
            ColumnLayout {
                visible: !!insp.n
                Layout.fillWidth: true
                spacing: Theme.s2
                LText { label: qsTr("Label"); value: insp.n ? insp.n.label : ""; onCommit: v => insp.doc.setNodeLabel(insp.n.id, v) }
                LSwitch { label: qsTr("Enabled (disabled nodes and their paths are skipped)"); checked: insp.n ? insp.n.enabled : true; onCommit: v => insp.doc.setNodeEnabled(insp.n.id, v) }
                Text { visible: !!insp.n && insp.n.status !== ""; Layout.fillWidth: true; wrapMode: Text.Wrap; color: insp.n ? Theme.severityColor(insp.n.status) : Theme.text; text: insp.n ? insp.n.statusText : "" }
            }

            Loader {
                Layout.fillWidth: true
                active: !!insp.n
                sourceComponent: !insp.n ? null
                                : insp.n.type === "input.video" ? videoInC
                                : insp.n.type === "input.audio" ? audioInC
                                : insp.n.type === "filter" ? filterC
                                : insp.n.type === "encoder" ? encoderC
                                : insp.n.type === "muxer" ? muxerC
                                : insp.n.type === "output.file" ? fileC
                                : insp.n.type === "output.network" ? netC
                                : postC
            }

            PillButton {
                visible: !!insp.n
                Layout.topMargin: Theme.s4
                text: qsTr("Delete node")
                tint: Theme.err
                kind: "secondary"
                onClicked: { insp.doc.removeNode(insp.n.id); insp.clearSelection() }
            }
            Item { height: Theme.s6 }
        }
    }

    // ================= per-type forms =================
    Component {
        id: videoInC
        ColumnLayout {
            spacing: Theme.s2
            SectionHeader { text: qsTr("Colour (overrides what the host reports)") }
            LCombo { label: qsTr("Range"); items: insp.rangeItems; value: insp.d.colorRange || "auto"; onCommit: v => insp.set("colorRange", v) }
            LCombo { label: qsTr("Matrix"); items: insp.spaceItems; value: insp.d.colorSpace || "auto"; onCommit: v => insp.set("colorSpace", v) }
            LCombo { label: qsTr("Primaries"); items: insp.primItems; value: insp.d.colorPrimaries || "auto"; onCommit: v => insp.set("colorPrimaries", v) }
            LCombo { label: qsTr("Transfer"); items: insp.trcItems; value: insp.d.colorTransfer || "auto"; onCommit: v => insp.set("colorTransfer", v) }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text3; font.pixelSize: 11; text: qsTr("PQ or HLG here makes Premiere render in BT.2100 and the encoder write HDR tags.") }
            SectionHeader { text: qsTr("Alpha and track") }
            LCombo { label: qsTr("Alpha"); items: [{ v: "auto", t: qsTr("Auto") }, { v: "keep", t: qsTr("Keep (if the codec can)") }, { v: "drop", t: qsTr("Drop") }]; value: insp.d.alpha || "auto"; onCommit: v => insp.set("alpha", v) }
            LText { label: qsTr("Host video track"); value: String(insp.d.track || 0); onCommit: v => insp.set("track", parseInt(v) || 0) }
        }
    }
    Component {
        id: audioInC
        ColumnLayout {
            spacing: Theme.s2
            readonly property bool mix: !Array.isArray(insp.d.tracks)
            SectionHeader { text: qsTr("Source") }
            LSwitch { label: qsTr("Sequence mix (all tracks)"); checked: parent.mix; onCommit: v => insp.set("tracks", v ? "mix" : [0]) }
            LText { visible: !parent.mix; label: qsTr("Host audio track number"); value: Array.isArray(insp.d.tracks) ? String(insp.d.tracks[0]) : "0"; help: qsTr("Premiere currently hands exporters the sequence mix only; per-track inputs are skipped there."); onCommit: v => insp.set("tracks", [parseInt(v) || 0]) }
            LCombo { label: qsTr("5.1 speaker labels"); items: [{ v: "5.1", t: qsTr("5.1 (back surrounds)") }, { v: "5.1(side)", t: qsTr("5.1 (side surrounds)") }]; value: insp.d.layout51 || "5.1"; onCommit: v => insp.set("layout51", v) }
            SectionHeader { text: qsTr("Stream metadata") }
            LText { label: qsTr("Language (ISO 639-2, e.g. eng, tur)"); value: insp.d.language || ""; onCommit: v => insp.set("language", v) }
            LText { label: qsTr("Title"); value: insp.d.title || ""; onCommit: v => insp.set("title", v) }
        }
    }
    Component {
        id: filterC
        ColumnLayout {
            spacing: Theme.s2
            readonly property var opts: studio.filterOptions(insp.d.filter)
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text2; text: (studio.filters.find(f => f.name === insp.d.filter) || {}).description || "" }
            SectionHeader { text: qsTr("Options") }
            Repeater {
                model: parent.opts
                delegate: OptionField {
                    required property var modelData
                    Layout.fillWidth: true
                    option: modelData
                    value: insp.opt(modelData.name)
                    onEdited: v => insp.sub("options", modelData.name, v)
                }
            }
            LText { label: qsTr("Raw options"); mono: true; value: insp.d.raw || ""; placeholder: "key=value:key=value"; help: qsTr("Appended verbatim to the filter's options."); onCommit: v => insp.set("raw", v) }
        }
    }
    Component {
        id: muxerC
        ColumnLayout {
            spacing: Theme.s2
            readonly property var opts: studio.muxerOptions(insp.d.format)
            FileDialog { id: attachDialog; title: qsTr("Attach a file (fonts, cover art…)"); onAccepted: { const p = selectedFile.toString().replace("file:///", ""); const a = (insp.d.attachments || []).slice(); a.push({ path: p }); insp.set("attachments", a); insp.doc.setDestinationTrusted("attachment", p, true) } }
            LCombo {
                label: qsTr("Container")
                items: studio.muxers.filter(m => ["mp4", "mov", "matroska", "webm", "mxf", "avi", "mpegts", "flv", "wav", "flac", "mp3", "gif", "webp", "image2", "apng", "nut", "ogg", "adts"].indexOf(m.name) >= 0).map(m => ({ v: m.name, t: m.name + " — " + m.longName }))
                value: insp.d.format || ""
                onCommit: v => insp.set("format", v)
            }
            LCombo { label: qsTr("Chapters"); items: [{ v: "markers", t: qsTr("From sequence markers") }, { v: "none", t: qsTr("None") }]; value: insp.d.chapters || "markers"; onCommit: v => insp.set("chapters", v) }
            SectionHeader { text: qsTr("Metadata") }
            LText { label: qsTr("Title"); value: insp.d.metadata ? (insp.d.metadata.title || "") : ""; onCommit: v => insp.sub("metadata", "title", v) }
            LText { label: qsTr("Comment"); value: insp.d.metadata ? (insp.d.metadata.comment || "") : ""; onCommit: v => insp.sub("metadata", "comment", v) }
            ColumnLayout {
                visible: insp.d.format === "matroska"
                Layout.fillWidth: true
                SectionHeader { text: qsTr("Attachments (MKV)") }
                Repeater {
                    model: insp.d.attachments || []
                    delegate: RowLayout {
                        id: attRow
                        required property var modelData
                        required property int index
                        readonly property string path: modelData && typeof modelData.path === "string" ? modelData.path : ""
                        readonly property bool ok: path === "" || insp.approved("attachment", path)
                        Layout.fillWidth: true
                        Text { text: attRow.path; elide: Text.ElideMiddle; Layout.fillWidth: true; color: attRow.ok ? Theme.text : Theme.warn }
                        Text { visible: !attRow.ok; text: qsTr("⚠ not approved, left out"); color: Theme.warn; font.pixelSize: 11 }
                        PillButton { compact: true; visible: !attRow.ok; kind: "primary"; text: qsTr("Approve"); onClicked: insp.doc.setDestinationTrusted("attachment", attRow.path, true); Accessible.name: qsTr("Approve attachment %1").arg(attRow.path) }
                        PillButton { compact: true; kind: "ghost"; text: "×"; onClicked: { const a = insp.d.attachments.slice(); a.splice(index, 1); insp.set("attachments", a.length ? a : null) } }
                    }
                }
                PillButton { compact: true; text: qsTr("Add attachment…"); onClicked: attachDialog.open() }
            }
            SectionHeader { text: qsTr("Muxer options") }
            Repeater {
                model: parent.opts
                delegate: OptionField {
                    required property var modelData
                    Layout.fillWidth: true
                    option: modelData
                    value: insp.opt(modelData.name)
                    onEdited: v => insp.sub("options", modelData.name, v)
                }
            }
        }
    }
    Component {
        id: fileC
        ColumnLayout {
            spacing: Theme.s2
            LText { id: fn; label: qsTr("File name"); mono: true; value: insp.d.filename || "{host_path}"; onCommit: v => insp.setApproved("filename", "file", v) }
            ApprovalCard {
                readonly property string pattern: typeof insp.d.filename === "string" && insp.d.filename !== "" ? insp.d.filename : "{host_path}"
                visible: !insp.approved("file", pattern)
                destKind: "file"
                value: pattern
                message: qsTr("⚠ Writes outside the folder you export to, and that isn't approved on this PC, so the export won't start. A scene from someone else could write anywhere: only approve a location you recognise.")
            }
            Text { text: qsTr("Tokens (click to append)"); color: Theme.text2; font.pixelSize: Theme.caption }
            Flow {
                Layout.fillWidth: true
                spacing: 4
                Repeater {
                    model: ["{host_path}", "{host_dir}", "{host_name}", "{scene}", "{date}", "{time}", "{iso_datetime}", "{width}", "{height}", "{fps}", "{ext}"]
                    delegate: PillButton { required property string modelData; compact: true; text: modelData; onClicked: insp.setApproved("filename", "file", (insp.d.filename || "") + modelData) }
                }
            }
            LCombo { label: qsTr("If the file exists"); items: [{ v: "ask-host", t: qsTr("Let the host decide") }, { v: "overwrite", t: qsTr("Overwrite") }, { v: "increment", t: qsTr("Add a number") }]; value: insp.d.overwrite || "ask-host"; onCommit: v => insp.set("overwrite", v) }
        }
    }
    Component {
        id: netC
        ColumnLayout {
            spacing: Theme.s2
            LText { label: qsTr("URL"); mono: true; value: insp.d.url || ""; placeholder: "srt://host:port  rtmp://…  udp://…"; onCommit: v => insp.setApproved("url", "network", v) }
            ApprovalCard {
                readonly property string url: typeof insp.d.url === "string" ? insp.d.url : ""
                visible: url !== "" && !insp.approved("network", url)
                destKind: "network"
                value: url
                message: qsTr("⚠ Sends the video to an address that isn't approved on this PC, so the export won't start. A scene from someone else could send your video anywhere: only approve an address you recognise.")
            }
            LSwitch { label: qsTr("Fail the export if this output fails"); checked: !!insp.d.failExportOnError; onCommit: v => insp.set("failExportOnError", v) }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text3; font.pixelSize: 11; text: qsTr("Sent by its own thread: a slow server never holds up the file outputs. If it can't keep up (about 10 s behind) or stops responding for 10 s, it's dropped, or the export fails when the switch above is on. For RTMP choose the FLV container; for SRT/UDP use MPEG-TS.") }
            SectionHeader { text: qsTr("Protocol options") }
            Repeater {
                model: Object.keys(insp.d.protocolOptions || {})
                delegate: RowLayout {
                    required property string modelData
                    Layout.fillWidth: true
                    Text { text: modelData; font.family: Theme.mono; color: Theme.text; Layout.preferredWidth: 110; elide: Text.ElideRight }
                    TextField { Layout.fillWidth: true; font.family: Theme.mono; text: String(insp.d.protocolOptions[modelData]); onEditingFinished: insp.sub("protocolOptions", modelData, text); Accessible.name: modelData }
                    PillButton { compact: true; kind: "ghost"; text: "×"; onClicked: insp.sub("protocolOptions", modelData, ""); Accessible.name: qsTr("Remove %1").arg(modelData) }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                TextField { id: poKey; Layout.preferredWidth: 110; placeholderText: "rw_timeout"; font.family: Theme.mono; Accessible.name: qsTr("Option name") }
                TextField { id: poVal; Layout.fillWidth: true; placeholderText: qsTr("value"); font.family: Theme.mono; Accessible.name: qsTr("Option value") }
                PillButton { compact: true; text: qsTr("Add"); enabled: poKey.text !== ""; onClicked: { insp.sub("protocolOptions", poKey.text, poVal.text); poKey.text = ""; poVal.text = "" } }
            }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text3; font.pixelSize: 11; text: qsTr("Examples: rw_timeout (µs), latency and passphrase (SRT), rtmp_live, pkt_size (UDP).") }
        }
    }
    Component {
        id: postC
        ColumnLayout {
            id: pp
            spacing: Theme.s2
            // Re-read on every doc change (approvals live outside the scene).
            readonly property bool trusted: { const dep = insp.doc.nodes; return insp.doc.isCommandTrusted(insp.n.id) }
            // A command the user types is theirs: approve it on this PC right away. Editing the
            // working folder keeps an approval the command already had (the pair is what is
            // approved), but never approves a command that came in someone else's scene.
            function commit(key, v) {
                const wasTrusted = pp.trusted
                insp.set(key, v)
                if (key === "command" ? v : (wasTrusted && insp.d.command)) insp.doc.setCommandTrusted(insp.n.id, true)
            }
            LText { label: qsTr("Command"); mono: true; value: insp.d.command || ""; placeholder: "\"C:\\tools\\notify.exe\" \"{output_path}\""; help: qsTr("Runs after a successful export. Tokens: {output_path} {output_dir} {output_name} {duration} {frames} {size_bytes} {scene} {date} {time}. Put quotes around paths."); onCommit: v => pp.commit("command", v) }
            LText { label: qsTr("Working folder"); value: insp.d.workingDir || ""; onCommit: v => pp.commit("workingDir", v) }
            LSwitch { label: qsTr("Wait for it to finish (output goes to the log)"); checked: insp.d.waitForExit !== false; onCommit: v => insp.set("waitForExit", v) }
            Rectangle {
                visible: !!insp.d.command
                Layout.fillWidth: true
                implicitHeight: trustCol.implicitHeight + 16
                radius: Theme.radiusControl
                readonly property color tone: pp.trusted ? Theme.ok : Theme.warn
                color: Qt.rgba(tone.r, tone.g, tone.b, 0.10)
                border.width: 1
                border.color: Qt.rgba(tone.r, tone.g, tone.b, 0.4)
                ColumnLayout {
                    id: trustCol
                    x: 8; y: 8
                    width: parent.width - 16
                    spacing: Theme.s1
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        color: Theme.text
                        text: pp.trusted ? qsTr("✓ Approved on this PC: Reflekt will run this command after exports.")
                                         : qsTr("⚠ Not approved on this PC, so it won't run. A scene from someone else can contain any command: only approve one you recognise.")
                    }
                    Text { visible: !pp.trusted; Layout.fillWidth: true; wrapMode: Text.WrapAnywhere; color: Theme.text2; font.family: Theme.mono; font.pixelSize: 11; text: insp.d.command || "" }
                    RowLayout {
                        PillButton { compact: true; visible: !pp.trusted; kind: "primary"; text: qsTr("Approve"); onClicked: insp.doc.setCommandTrusted(insp.n.id, true) }
                        PillButton { compact: true; visible: pp.trusted; text: qsTr("Revoke"); onClicked: insp.doc.setCommandTrusted(insp.n.id, false) }
                    }
                }
            }
        }
    }
    Component {
        id: encoderC
        ColumnLayout {
            id: enc
            spacing: Theme.s2
            readonly property var info: studio.encoderInfo(insp.d.encoder)
            readonly property var opts: studio.encoderOptions(insp.d.encoder)
            readonly property bool video: insp.d.media === "video"
            property string search: ""
            readonly property var shown: {
                const s = search.toLowerCase()
                const set = opts.filter(o => insp.opt(o.name) !== "")
                const rest = opts.filter(o => insp.opt(o.name) === "" && (s === "" || (o.name + " " + (o.help || "")).toLowerCase().indexOf(s) >= 0))
                return set.concat(s === "" ? rest.slice(0, 30) : rest)
            }

            Flow {
                Layout.fillWidth: true
                spacing: 6
                Chip { text: enc.info.longName || insp.d.encoder || ""; tone: Theme.text2 }
                Chip { visible: !!enc.info.hardware; text: enc.info.usable ? qsTr("GPU ✓") : qsTr("GPU unavailable"); tone: enc.info.usable ? Theme.ok : Theme.err; filled: true }
                Chip { visible: !!enc.info.experimental; text: qsTr("experimental"); tone: Theme.warn }
            }
            Text { visible: !!enc.info.reason; Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.err; text: enc.info.reason || "" }

            SectionHeader { text: enc.video ? qsTr("Format") : qsTr("Audio format") }
            LCombo {
                visible: enc.video
                label: qsTr("Pixel format")
                items: [{ v: "auto", t: qsTr("Auto (deepest the source needs)") }].concat((enc.info.pixelFormats || []).filter(p => p.indexOf("cuda") < 0 && p.indexOf("d3d") < 0 && p.indexOf("qsv") < 0 && p.indexOf("vulkan") < 0).map(p => ({ v: p, t: p })))
                value: insp.d.pixelFormat || "auto"
                onCommit: v => insp.set("pixelFormat", v === "auto" ? null : v)
            }
            LCombo {
                visible: !enc.video
                label: qsTr("Sample format")
                items: [{ v: "auto", t: qsTr("Auto") }].concat((enc.info.sampleFormats || []).map(p => ({ v: p, t: p })))
                value: insp.d.sampleFormat || "auto"
                onCommit: v => insp.set("sampleFormat", v === "auto" ? null : v)
            }
            LCombo {
                visible: !enc.video
                label: qsTr("Sample rate")
                items: [{ v: "auto", t: qsTr("Same as the sequence") }].concat(((enc.info.sampleRates || []).length ? enc.info.sampleRates : [44100, 48000, 96000]).map(r => ({ v: String(r), t: r + " Hz" })))
                value: insp.d.sampleRate ? String(insp.d.sampleRate) : "auto"
                onCommit: v => insp.set("sampleRate", v === "auto" ? null : parseInt(v))
            }
            LCombo {
                visible: !enc.video
                label: qsTr("Channels")
                items: [{ v: "auto", t: qsTr("Same as the sequence") }, { v: "mono", t: qsTr("Mono") }, { v: "stereo", t: qsTr("Stereo") }, { v: "5.1", t: "5.1" }, { v: "5.1(side)", t: "5.1 (side)" }, { v: "7.1", t: "7.1" }]
                value: insp.d.channelLayout || "auto"
                onCommit: v => insp.set("channelLayout", v === "auto" ? null : v)
            }

            SectionHeader { text: qsTr("Rate and structure") }
            LText { label: qsTr("Bitrate (b)"); value: insp.g("bitrate"); placeholder: qsTr("e.g. %1").arg(enc.video ? "12M" : "320k"); onCommit: v => insp.sub("global", "bitrate", v) }
            LText { visible: enc.video; label: qsTr("Max rate (maxrate)"); value: insp.g("maxrate"); placeholder: qsTr("e.g. %1").arg("40M"); onCommit: v => insp.sub("global", "maxrate", v) }
            LText { visible: enc.video; label: qsTr("Buffer size (bufsize)"); value: insp.g("bufsize"); placeholder: qsTr("e.g. %1").arg("80M"); onCommit: v => insp.sub("global", "bufsize", v) }
            RowLayout {
                visible: enc.video
                Layout.fillWidth: true
                LText { label: qsTr("GOP (g)"); value: insp.g("g"); placeholder: qsTr("auto"); onCommit: v => insp.sub("global", "g", v === "" ? null : parseInt(v)) }
                LText { label: qsTr("B-frames (bf)"); value: insp.g("bf"); placeholder: qsTr("auto"); onCommit: v => insp.sub("global", "bf", v === "" ? null : parseInt(v)) }
            }
            RowLayout {
                Layout.fillWidth: true
                LText { label: qsTr("Threads"); value: insp.g("threads"); placeholder: qsTr("auto"); onCommit: v => insp.sub("global", "threads", v === "" ? null : parseInt(v)) }
                LText { visible: !!enc.info.sliceThreads; label: qsTr("Slices"); value: insp.g("slices"); placeholder: qsTr("auto"); onCommit: v => insp.sub("global", "slices", v === "" ? null : parseInt(v)) }
                LText { visible: enc.video; label: qsTr("Codec tag"); value: insp.g("codecTag"); placeholder: { const e = insp.d.encoder || ""; return e.indexOf("hevc") >= 0 || e.indexOf("265") >= 0 ? "hvc1" : e.indexOf("264") >= 0 ? "avc1" : "" } onCommit: v => insp.sub("global", "codecTag", v) }
            }
            LSwitch { visible: !!enc.info.experimental; label: qsTr("Allow experimental encoder"); checked: !!insp.d.allowExperimental; onCommit: v => insp.set("allowExperimental", v ? true : null) }

            SectionHeader { text: qsTr("Encoder options (%1)").arg(enc.opts.length) }
            TextField { Layout.fillWidth: true; placeholderText: qsTr("Filter options…"); onTextChanged: enc.search = text; Accessible.name: qsTr("Filter options") }
            Repeater {
                model: enc.shown
                delegate: OptionField {
                    required property var modelData
                    Layout.fillWidth: true
                    option: modelData
                    value: insp.opt(modelData.name)
                    onEdited: v => insp.sub("options", modelData.name, v)
                }
            }
            Text { visible: enc.search === "" && enc.opts.length > 30; text: qsTr("Showing the first 30 – search to see all."); color: Theme.text3; font.pixelSize: 11 }
            RowLayout {
                Layout.fillWidth: true
                TextField { id: customKey; Layout.preferredWidth: 120; placeholderText: qsTr("option"); font.family: Theme.mono }
                TextField { id: customVal; Layout.fillWidth: true; placeholderText: qsTr("value"); font.family: Theme.mono }
                PillButton { compact: true; text: qsTr("Add"); enabled: customKey.text !== ""; onClicked: { insp.sub("options", customKey.text, customVal.text); customKey.text = ""; customVal.text = "" } }
            }

            ColumnLayout {
                id: hdr
                visible: enc.video
                Layout.fillWidth: true
                spacing: Theme.s2
                readonly property var sd: insp.d.sideData || ({})
                readonly property var md: sd.masteringDisplay || ({})
                readonly property var cl: sd.contentLight || ({})
                function setSide(key, value) { const s = Object.assign({}, sd); if (value === null) delete s[key]; else s[key] = value; insp.set("sideData", Object.keys(s).length ? s : null) }
                function setMd(key, value) { const m = Object.assign({}, md); m[key] = value; setSide("masteringDisplay", m) }
                SectionHeader { text: qsTr("HDR and side data") }
                LSwitch {
                    label: qsTr("Mastering display (SMPTE ST 2086)")
                    checked: !!hdr.sd.masteringDisplay
                    onCommit: v => hdr.setSide("masteringDisplay", v ? { r: [0.68, 0.32], g: [0.265, 0.69], b: [0.15, 0.06], whitePoint: [0.3127, 0.329], minLuminance: 0.0001, maxLuminance: 1000 } : null)
                }
                Repeater {
                    model: hdr.sd.masteringDisplay ? [["r", qsTr("Red")], ["g", qsTr("Green")], ["b", qsTr("Blue")], ["whitePoint", qsTr("White point")]] : []
                    delegate: RowLayout {
                        id: prim
                        required property var modelData
                        readonly property var pair: hdr.md[modelData[0]] || [0, 0]
                        Layout.fillWidth: true
                        Text { text: prim.modelData[1]; color: Theme.text2; Layout.preferredWidth: 80 }
                        TextField { Layout.fillWidth: true; text: String(prim.pair[0]); Accessible.name: prim.modelData[1] + " x"; onEditingFinished: hdr.setMd(prim.modelData[0], [parseFloat(text), prim.pair[1]]) }
                        TextField { Layout.fillWidth: true; text: String(prim.pair[1]); Accessible.name: prim.modelData[1] + " y"; onEditingFinished: hdr.setMd(prim.modelData[0], [prim.pair[0], parseFloat(text)]) }
                    }
                }
                RowLayout {
                    visible: !!hdr.sd.masteringDisplay
                    Layout.fillWidth: true
                    LText { label: qsTr("Min nits"); value: hdr.md.minLuminance !== undefined ? String(hdr.md.minLuminance) : ""; onCommit: v => hdr.setMd("minLuminance", parseFloat(v)) }
                    LText { label: qsTr("Max nits"); value: hdr.md.maxLuminance !== undefined ? String(hdr.md.maxLuminance) : ""; onCommit: v => hdr.setMd("maxLuminance", parseFloat(v)) }
                }
                RowLayout {
                    Layout.fillWidth: true
                    LText { label: qsTr("MaxCLL"); value: hdr.cl.maxCLL !== undefined ? String(hdr.cl.maxCLL) : ""; placeholder: "1000"; onCommit: v => hdr.setSide("contentLight", v === "" ? null : { maxCLL: parseInt(v), maxFALL: hdr.cl.maxFALL || 400 }) }
                    LText { label: qsTr("MaxFALL"); value: hdr.cl.maxFALL !== undefined ? String(hdr.cl.maxFALL) : ""; placeholder: "400"; onCommit: v => hdr.setSide("contentLight", v === "" ? null : { maxCLL: hdr.cl.maxCLL || 1000, maxFALL: parseInt(v) }) }
                }
                LCombo { label: qsTr("Stereo 3D"); items: [{ v: "none", t: qsTr("None") }, { v: "sbs", t: qsTr("Side by side") }, { v: "tb", t: qsTr("Top/bottom") }, { v: "frame-sequence", t: qsTr("Frame sequence") }]; value: hdr.sd.stereo3d || "none"; onCommit: v => hdr.setSide("stereo3d", v === "none" ? null : v) }
                LCombo { label: qsTr("Spherical (360°)"); items: [{ v: "none", t: qsTr("None") }, { v: "equirectangular", t: qsTr("Equirectangular") }, { v: "cubemap", t: qsTr("Cubemap") }]; value: hdr.sd.spherical || "none"; onCommit: v => hdr.setSide("spherical", v === "none" ? null : v) }
            }

            SectionHeader { text: qsTr("Will send") }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: sendText.implicitHeight + 16
                radius: Theme.radiusControl
                color: Theme.canvas
                Text { id: sendText; x: 8; y: 8; width: parent.width - 16; wrapMode: Text.WrapAnywhere; color: Theme.text2; font.family: Theme.mono; font.pixelSize: 11; text: JSON.stringify(insp.d, null, 2) }
            }
        }
    }
}
