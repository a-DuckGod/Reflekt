import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Reflekt.Ui

// Right-hand inspector. No node selected: scene properties, checks and JSON.
// A node selected: a typed form for that node (never a modal dialog).
GlassPanel {
    id: insp
    property var doc
    property string nodeId: ""
    signal clearSelection()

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
        property var check: null  // function(text): "" or what is wrong with it; runs as you type
        readonly property string problem: check ? check(input.text) : ""
        signal commit(string v)
        Layout.fillWidth: true
        spacing: 2
        Text { text: lt.label; color: Theme.text2; font.pixelSize: Theme.caption }
        Field {
            id: input
            Layout.fillWidth: true
            text: lt.value
            placeholderText: lt.placeholder
            font.family: lt.mono ? Theme.mono : Theme.fontFamily
            invalid: lt.problem !== ""
            // A value that fails its check stays in the box, marked, and out of the scene.
            onEditingFinished: if (text !== lt.value && lt.problem === "") lt.commit(text)
            Accessible.name: lt.label
        }
        Text { visible: lt.problem !== ""; text: lt.problem; color: Theme.err; font.pixelSize: Theme.caption; wrapMode: Text.Wrap; Layout.fillWidth: true; Accessible.role: Accessible.AlertMessage }
        Text { visible: lt.help !== "" && lt.problem === ""; text: lt.help; color: Theme.text3; font.pixelSize: Theme.caption; wrapMode: Text.Wrap; Layout.fillWidth: true }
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
            Text { Layout.fillWidth: true; wrapMode: Text.WrapAnywhere; color: Theme.text2; font.family: Theme.mono; font.pixelSize: Theme.caption; text: ac.value }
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
        ToggleSwitch { checked: lsw.checked; onToggled: lsw.commit(checked); Accessible.name: lsw.label }
    }

    // ---- live checks for the typed fields (what the scene schema and FFmpeg accept) ----
    function rateCheck(v) { return v === "" || /^\d+(\.\d+)?[kKmMgG]?$/.test(v.trim()) ? "" : qsTr("A number, with k or M if you like: 8M, 320k") }
    function intCheck(min) { return v => v === "" || (/^-?\d+$/.test(v.trim()) && parseInt(v) >= min) ? "" : qsTr("A whole number, %1 or more").arg(min) }
    function numberCheck(v) { return v === "" || !isNaN(Number(v)) ? "" : qsTr("Expects a number") }

    // Encoder form: whether the Advanced part is open (kept while moving between nodes).
    property bool advancedOpen: false
    property bool jsonOpen: false
    component Disclosure: ItemDelegate {
        id: dis
        property string label
        property string note
        property bool open: false
        Layout.fillWidth: true
        Layout.topMargin: Theme.s2
        implicitHeight: 38
        hoverEnabled: true
        Accessible.role: Accessible.Button
        Accessible.name: dis.label + (dis.open ? qsTr(", open") : qsTr(", closed"))
        background: Rectangle {
            radius: Theme.radiusControl
            color: dis.down ? Theme.border : dis.hovered ? Theme.hover : "transparent"
            border.width: 1
            border.color: Theme.border
            Behavior on color { ColorAnimation { duration: Theme.fast } }
        }
        // Even padding all round, and every piece centred on the row: the "›" text character
        // sat on the font's baseline, low and to the left of the box's middle.
        leftPadding: Theme.s3
        rightPadding: Theme.s3
        topPadding: 0
        bottomPadding: 0
        contentItem: RowLayout {
            spacing: Theme.s2
            Icon {
                Layout.alignment: Qt.AlignVCenter
                Layout.preferredWidth: 14
                Layout.preferredHeight: 14
                name: "chevronRight"
                size: 12
                color: Theme.text2
                rotation: dis.open ? 90 : 0
                Behavior on rotation { NumberAnimation { duration: Theme.fast; easing.type: Theme.ease } }
            }
            Text { Layout.alignment: Qt.AlignVCenter; verticalAlignment: Text.AlignVCenter; text: dis.label; color: Theme.text; font.weight: Font.DemiBold }
            Text { Layout.alignment: Qt.AlignVCenter; Layout.fillWidth: true; verticalAlignment: Text.AlignVCenter; horizontalAlignment: Text.AlignRight; elide: Text.ElideLeft; text: dis.note; color: Theme.text2; font.pixelSize: Theme.caption }
        }
    }

    readonly property var autoItem: [{ v: "auto", t: qsTr("Auto (from host)") }]
    readonly property var rangeItems: autoItem.concat([{ v: "tv", t: qsTr("Limited (TV)") }, { v: "pc", t: qsTr("Full (PC)") }])
    readonly property var spaceItems: autoItem.concat([{ v: "bt709", t: "BT.709" }, { v: "bt2020nc", t: "BT.2020 NCL" }, { v: "smpte170m", t: "BT.601 (SMPTE 170M)" }])
    readonly property var primItems: autoItem.concat([{ v: "bt709", t: "BT.709" }, { v: "bt2020", t: "BT.2020" }, { v: "smpte432", t: "Display P3" }])
    readonly property var trcItems: autoItem.concat([{ v: "bt709", t: "BT.709 (SDR)" }, { v: "smpte2084", t: "PQ / ST 2084 (HDR10)" }, { v: "arib-std-b67", t: "HLG" }, { v: "iec61966-2-1", t: "sRGB" }])

    onNodeIdChanged: scroll.contentItem.contentY = 0  // each node's form starts at the top
    // Opens the encoder form's Advanced part and brings its end into view (the self-test's screenshots).
    function revealAdvanced() {
        advancedOpen = true
        revealTimer.restart()  // after the form has grown
    }
    Timer { id: revealTimer; interval: 250; onTriggered: scroll.contentItem.contentY = Math.max(0, scroll.contentItem.contentHeight - scroll.height) }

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
                    text: insp.n ? insp.n.title : qsTr("Scene details")
                    color: Theme.text
                    font.pixelSize: Theme.title
                    font.family: Theme.fontDisplay
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }
                PillButton { visible: !!insp.n; compact: true; kind: "ghost"; text: qsTr("Close"); onClicked: insp.clearSelection() }
            }
            Text { visible: !!insp.n; text: insp.n ? insp.n.type : ""; color: Theme.text3; font.family: Theme.mono; font.pixelSize: Theme.caption }
            // What the checks say about this node, updated as it is edited.
            Repeater {
                model: insp.n && insp.doc ? insp.doc.findings.filter(f => f.nodeId === insp.n.id) : []
                delegate: RowLayout {
                    id: nf
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: Theme.s2
                    Chip { Layout.alignment: Qt.AlignTop; text: Theme.severityLabel(nf.modelData.severity); tone: Theme.severityColor(nf.modelData.severity); filled: true }
                    Text { Layout.fillWidth: true; wrapMode: Text.Wrap; text: nf.modelData.message; color: Theme.text }
                }
            }

            // ---------------- scene (nothing selected) ----------------
            ColumnLayout {
                visible: !insp.n && !!insp.doc
                Layout.fillWidth: true
                spacing: Theme.s2
                LText { label: qsTr("Name"); value: insp.doc ? insp.doc.name : ""; onCommit: v => insp.doc.name = v }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text { text: qsTr("Description"); color: Theme.text2; font.pixelSize: Theme.caption; Layout.fillWidth: true }
                    TextArea {
                        id: descArea
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.max(90, contentHeight + topPadding + bottomPadding)  // grows with the text; the inspector scrolls
                        wrapMode: TextEdit.Wrap
                        text: insp.doc ? insp.doc.description : ""
                        onEditingFinished: if (insp.doc && text !== insp.doc.description) insp.doc.description = text
                        Accessible.name: qsTr("Description")
                        // Tab moves on (no keyboard trap, no stray tab characters in the description).
                        Keys.onTabPressed: e => { nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason); e.accepted = true }
                        Keys.onBacktabPressed: e => { nextItemInFocusChain(false).forceActiveFocus(Qt.BacktabFocusReason); e.accepted = true }
                        hoverEnabled: true
                        background: Rectangle {  // same states as Field
                            radius: Theme.radiusControl
                            color: Theme.surfaceSolid
                            border.width: descArea.activeFocus ? 2 : 1
                            border.color: descArea.activeFocus ? Theme.accent : descArea.hovered ? Theme.borderStrong : Theme.border
                        }
                    }
                    Text { text: qsTr("Shown as the tooltip in Premiere's list and in the library."); color: Theme.text3; font.pixelSize: Theme.caption; wrapMode: Text.Wrap; Layout.fillWidth: true }
                }
                SectionHeader { text: qsTr("Checks") }
                Row { visible: !!insp.doc && insp.doc.findings.length === 0; spacing: 6; Icon { name: "ok"; size: 13; color: Theme.ok; anchors.verticalCenter: parent.verticalCenter } Text { text: qsTr("No problems found"); color: Theme.ok } }
                Repeater {
                    model: insp.doc ? insp.doc.findings : []
                    delegate: ColumnLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 2
                        RowLayout {
                            Layout.fillWidth: true
                            Chip { text: Theme.severityLabel(modelData.severity); tone: Theme.severityColor(modelData.severity); filled: true }
                            // the node's title (its id for experts, in the tooltip)
                            Text {
                                readonly property var nd: modelData.nodeId && insp.doc ? insp.doc.node(modelData.nodeId) : ({})
                                text: nd.title || modelData.nodeId || ""
                                color: Theme.text2; font.pixelSize: Theme.caption; elide: Text.ElideRight; Layout.fillWidth: true
                                ToolTip.visible: !!modelData.nodeId && idMouse.containsMouse
                                ToolTip.text: modelData.nodeId || ""
                                MouseArea { id: idMouse; anchors.fill: parent; hoverEnabled: true }
                            }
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
                ColumnLayout {
                    readonly property var e: insp.doc ? insp.doc.estimate : ({})
                    Layout.fillWidth: true
                    spacing: 2
                    Text {
                        text: parent.e.targetSizeMB ? qsTr("At most %1 MB").arg(parent.e.targetSizeMB)
                            : parent.e.mbPerMinute ? qsTr("≈ %1 MB per minute").arg(parent.e.mbPerMinute.toFixed(0)) : qsTr("–")
                        color: Theme.text; font.weight: Font.DemiBold
                    }
                    Text {
                        visible: !!parent.e.targetSizeMB
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        color: Theme.text2
                        font.pixelSize: Theme.caption
                        text: qsTr("Whatever the export's length: the bitrate is set when it starts. · %1").arg(parent.e.basis || "")
                    }
                    Text {
                        visible: !!parent.e.mbPerMinute
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        color: Theme.text2
                        font.pixelSize: Theme.caption
                        text: parent.e.mbPerMinute ? qsTr("%1–%2 MB/min depending on content · video %3 Mb/s · audio %4 kb/s · %5").arg(parent.e.low.toFixed(0)).arg(parent.e.high.toFixed(0)).arg(parent.e.videoMbps.toFixed(1)).arg(parent.e.audioKbps.toFixed(0)).arg(parent.e.basis) : ""
                    }
                }
                // The raw file: for experts, closed until asked for.
                Disclosure {
                    visible: studio.advancedUi
                    label: qsTr("Scene JSON")
                    open: insp.jsonOpen
                    onClicked: insp.jsonOpen = !insp.jsonOpen
                }
                ColumnLayout {
                    visible: studio.advancedUi && insp.jsonOpen
                    Layout.fillWidth: true
                    spacing: Theme.s2
                    PillButton { compact: true; text: qsTr("Copy JSON"); onClicked: studio.copyText(insp.doc.json) }
                    ScrollView {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.min(jsonArea.implicitHeight + 4, 360)
                        clip: true
                        background: Rectangle { radius: Theme.radiusControl; color: Theme.canvas }
                        TextArea {
                            id: jsonArea
                            readOnly: true
                            selectByMouse: true
                            text: insp.jsonOpen && insp.doc ? insp.doc.json : ""  // laid out only when shown
                            color: Theme.text2
                            font.family: Theme.mono
                            font.pixelSize: Theme.caption
                            wrapMode: TextEdit.WrapAnywhere
                            background: null
                            Accessible.name: qsTr("Scene JSON")
                        }
                    }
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
                readonly property string nodeType: insp.n ? insp.n.type : ""
                Layout.fillWidth: true
                active: nodeType !== ""
                sourceComponent: nodeType === "" ? null
                                : nodeType === "input.video" ? videoInC
                                : nodeType === "input.audio" ? audioInC
                                : nodeType === "filter" ? filterC
                                : nodeType === "encoder" ? encoderC
                                : nodeType === "muxer" ? muxerC
                                : nodeType === "output.file" ? fileC
                                : nodeType === "output.network" ? netC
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
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text3; font.pixelSize: Theme.caption; text: qsTr("PQ or HLG here makes Premiere render in BT.2100 and the encoder write HDR tags.") }
            SectionHeader { text: qsTr("Alpha and track") }
            LCombo { label: qsTr("Alpha"); items: [{ v: "auto", t: qsTr("Auto") }, { v: "keep", t: qsTr("Keep (if the codec can)") }, { v: "drop", t: qsTr("Drop") }]; value: insp.d.alpha || "auto"; onCommit: v => insp.set("alpha", v) }
            LText { label: qsTr("Host video track"); value: String(insp.d.track || 0); check: insp.intCheck(0); onCommit: v => insp.set("track", parseInt(v) || 0) }
        }
    }
    Component {
        id: audioInC
        ColumnLayout {
            spacing: Theme.s2
            readonly property bool mix: !Array.isArray(insp.d.tracks)
            SectionHeader { text: qsTr("Source") }
            LSwitch { label: qsTr("Sequence mix (all tracks)"); checked: parent.mix; onCommit: v => insp.set("tracks", v ? "mix" : [0]) }
            LText { visible: !parent.mix; label: qsTr("Host audio track number"); value: Array.isArray(insp.d.tracks) ? String(insp.d.tracks[0]) : "0"; check: insp.intCheck(0); help: qsTr("In Premiere, set the sequence's audio master to Multichannel and route each track to a channel pair: track n is master channels 2n+1 and 2n+2 (track 0 = channels 1-2)."); onCommit: v => insp.set("tracks", [parseInt(v) || 0]) }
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
            readonly property string filterName: insp.d.filter || ""
            readonly property var opts: studio.filterOptions(filterName)
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text2; text: (studio.filters.find(f => f.name === parent.filterName) || {}).description || "" }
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
            readonly property string fmtName: insp.d.format || ""
            readonly property var opts: studio.muxerOptions(fmtName)
            FileDialog { id: attachDialog; title: qsTr("Attach a file (fonts, cover art…)"); onAccepted: { const p = studio.urlToLocalPath(selectedFile); if (p === "") return; const a = (insp.d.attachments || []).slice(); a.push({ path: p }); insp.set("attachments", a); insp.doc.setDestinationTrusted("attachment", p, true) } }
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
                        Text { visible: !attRow.ok; text: qsTr("⚠ not approved, left out"); color: Theme.warn; font.pixelSize: Theme.caption }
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
            LSwitch {
                label: qsTr("Send at real-time pace")
                checked: typeof insp.d.realtime === "boolean" ? insp.d.realtime : !/^https?:\/\//.test(insp.d.url || "")
                onCommit: v => insp.set("realtime", v)
            }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text3; font.pixelSize: Theme.caption; text: qsTr("Sent by its own thread. At real-time pace, as Twitch, YouTube and other live servers expect, the export takes as long as the video, file outputs included; turn it off to send as fast as it encodes. A server that falls far behind or stops responding for 10 s is dropped, or fails the export when 'Fail the export' is on. For RTMP choose the FLV container; for SRT/UDP use MPEG-TS.") }
            SectionHeader { text: qsTr("Protocol options") }
            Repeater {
                model: Object.keys(insp.d.protocolOptions || {})
                delegate: RowLayout {
                    required property string modelData
                    Layout.fillWidth: true
                    Text { text: modelData; font.family: Theme.mono; color: Theme.text; Layout.preferredWidth: 110; elide: Text.ElideRight }
                    Field { Layout.fillWidth: true; font.family: Theme.mono; text: String(insp.d.protocolOptions[modelData]); onEditingFinished: insp.sub("protocolOptions", modelData, text); Accessible.name: modelData }
                    PillButton { compact: true; kind: "ghost"; text: "×"; onClicked: insp.sub("protocolOptions", modelData, ""); Accessible.name: qsTr("Remove %1").arg(modelData) }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Field { id: poKey; Layout.preferredWidth: 110; placeholderText: "rw_timeout"; font.family: Theme.mono; Accessible.name: qsTr("Option name") }
                Field { id: poVal; Layout.fillWidth: true; placeholderText: qsTr("value"); font.family: Theme.mono; Accessible.name: qsTr("Option value") }
                PillButton { compact: true; text: qsTr("Add"); enabled: poKey.text !== ""; onClicked: { insp.sub("protocolOptions", poKey.text, poVal.text); poKey.text = ""; poVal.text = "" } }
            }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text3; font.pixelSize: Theme.caption; text: qsTr("Examples: rw_timeout (µs), latency and passphrase (SRT), rtmp_live, pkt_size (UDP).") }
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
                    Text { visible: !pp.trusted; Layout.fillWidth: true; wrapMode: Text.WrapAnywhere; color: Theme.text2; font.family: Theme.mono; font.pixelSize: Theme.caption; text: insp.d.command || "" }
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
            readonly property string encName: insp.d.encoder || ""
            readonly property string setOptKeys: {
                const o = insp.d && insp.d.options ? insp.d.options : null
                if (!o) return ""
                const keys = []
                for (const k in o) {
                    const v = o[k]
                    if (v !== undefined && v !== null && String(v) !== "") keys.push(k)
                }
                keys.sort()
                return keys.join(",")
            }
            readonly property var info: studio.encoderInfo(encName)
            readonly property var opts: studio.encoderOptions(encName)
            readonly property bool video: insp.d.media === "video"
            property string search: ""
            property bool advLoaded: false
            readonly property bool advOpen: insp.advancedOpen
            onAdvOpenChanged: if (advOpen) advLoaded = true
            Component.onCompleted: if (advOpen) advLoaded = true
            // The options most presets are built from, in the order people reach for them.
            // The ones this encoder has come first; everything else is under Advanced.
            readonly property var keyNames: ["preset", "tune", "rc", "crf", "cq", "qp", "global_quality", "profile", "level", "quality", "compression_level", "vbr", "application"]
            readonly property var basic: {
                const byName = {}
                for (const o of opts) byName[o.name] = o
                const out = keyNames.filter(k => byName[k]).map(k => byName[k])
                const setSet = new Set(setOptKeys === "" ? [] : setOptKeys.split(","))
                for (const o of opts) if (setSet.has(o.name) && keyNames.indexOf(o.name) < 0) out.push(o)  // whatever the scene sets stays in view
                return out
            }
            readonly property var rest: {
                if (!insp.advancedOpen) return []
                // By name: the same option read twice from the list is not the same object.
                const s = search.toLowerCase(), shown = new Set(basic.map(o => o.name))
                return opts.filter(o => !shown.has(o.name) && (s === "" || (o.name + " " + (o.help || "")).toLowerCase().indexOf(s) >= 0))
            }
            // Options the scene sets that aren't in this encoder's own list.
            readonly property var foreign: {
                const known = new Set(opts.map(o => o.name))
                return (setOptKeys === "" ? [] : setOptKeys.split(",")).filter(k => !known.has(k))
            }
            readonly property var pixelFormats: (info.pixelFormats || []).filter(p => p.indexOf("cuda") < 0 && p.indexOf("d3d") < 0 && p.indexOf("qsv") < 0 && p.indexOf("vulkan") < 0)
            readonly property string args: { const dep = insp.d; return insp.n ? insp.doc.ffmpegArgs(insp.n.id) : "" }
            readonly property int advancedSet: ["maxrate", "bufsize", "g", "bf", "threads", "slices", "codecTag"].filter(k => insp.g(k) !== "").length + (insp.d.sideData ? 1 : 0)

            Flow {
                Layout.fillWidth: true
                spacing: 6
                Chip { text: enc.info.longName || insp.d.encoder || ""; tone: Theme.text2 }
                Chip { visible: !!enc.info.hardware; icon: enc.info.usable ? "check" : ""; text: enc.info.usable ? qsTr("GPU") : qsTr("GPU unavailable"); tone: enc.info.usable ? Theme.ok : Theme.err; filled: true }
                Chip { visible: !!enc.info.experimental; text: qsTr("experimental"); tone: Theme.warn }
            }
            Text { visible: !!enc.info.reason; Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.err; text: enc.info.reason || "" }

            // ---------------- what FFmpeg gets ----------------
            SectionHeader { text: qsTr("FFmpeg arguments") }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: argsText.implicitHeight + 16
                radius: Theme.radiusControl
                color: Theme.canvas
                border.width: 1
                border.color: Theme.border
                Text {
                    id: argsText
                    x: 8; y: 8
                    width: parent.width - 16
                    wrapMode: Text.Wrap
                    color: Theme.text
                    font.family: Theme.mono
                    font.pixelSize: 12
                    text: enc.args
                    Accessible.name: qsTr("FFmpeg arguments: %1").arg(enc.args)
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text3; font.pixelSize: Theme.caption; text: qsTr("This node's settings, written the way ffmpeg.exe takes them. It follows every change.") }
                PillButton { compact: true; text: qsTr("Copy"); onClicked: { studio.copyText(enc.args); studio.showToast(qsTr("Copied")) } }
            }

            // ---------------- basics ----------------
            SectionHeader { text: qsTr("Basics") }
            LCombo {
                visible: enc.video
                label: qsTr("Pixel format")
                items: [{ v: "auto", t: qsTr("Auto (deepest the source needs)") }].concat(enc.pixelFormats.map(p => ({ v: p, t: p })))
                value: insp.d.pixelFormat || "auto"
                onCommit: v => insp.set("pixelFormat", v === "auto" ? null : v)
            }
            Text {
                visible: enc.video && !!insp.d.pixelFormat && enc.pixelFormats.length > 0 && enc.pixelFormats.indexOf(insp.d.pixelFormat) < 0
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: Theme.err
                font.pixelSize: Theme.caption
                text: qsTr("The scene asks for %1, which %2 doesn't take. Pick one from the list.").arg(insp.d.pixelFormat || "").arg(insp.d.encoder || "")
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
            LText { label: qsTr("Bitrate (b)"); value: insp.g("bitrate"); placeholder: qsTr("e.g. %1").arg(enc.video ? "12M" : "320k"); check: insp.rateCheck; onCommit: v => insp.sub("global", "bitrate", v) }
            LText {
                // Only encoders that keep to a bitrate can aim at a size (not ProRes, FFV1, ...);
                // a limit already set stays visible so it can be cleared.
                visible: enc.video && (enc.info.sizeTarget !== false || insp.g("targetSizeMB") !== "")
                label: qsTr("Fit in (MB)")
                value: insp.g("targetSizeMB")
                placeholder: qsTr("no limit")
                check: v => v !== "" && enc.info.sizeTarget === false ? qsTr("%1 can't aim at a file size; leave this empty.").arg(enc.encName)
                    : v === "" || (/^\d+(\.\d+)?$/.test(v.trim()) && parseFloat(v) > 0) ? "" : qsTr("A size in MB, for example 10")
                onCommit: v => insp.sub("global", "targetSizeMB", v === "" ? null : parseFloat(v))
            }
            Repeater {
                model: enc.basic
                delegate: OptionField {
                    required property var modelData
                    Layout.fillWidth: true
                    option: modelData
                    value: insp.opt(modelData.name)
                    onEdited: v => insp.sub("options", modelData.name, v)
                }
            }
            Repeater {
                model: enc.foreign
                delegate: ColumnLayout {
                    id: fo
                    required property string modelData
                    Layout.fillWidth: true
                    spacing: 2
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.s1
                        Text { text: fo.modelData; color: Theme.text; font.weight: Font.DemiBold; font.family: Theme.mono; font.pixelSize: Theme.caption; Layout.fillWidth: true; elide: Text.ElideRight }
                        PillButton { compact: true; kind: "ghost"; text: qsTr("Remove"); onClicked: insp.sub("options", fo.modelData, ""); Accessible.name: qsTr("Remove %1").arg(fo.modelData) }
                    }
                    Field {
                        Layout.fillWidth: true
                        font.family: Theme.mono
                        text: insp.opt(fo.modelData)
                        onEditingFinished: if (text !== insp.opt(fo.modelData)) insp.sub("options", fo.modelData, text)
                        Accessible.name: fo.modelData
                    }
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        color: Theme.warn
                        font.pixelSize: Theme.caption
                        text: qsTr("Not in %1's own option list. FFmpeg still takes it if it is a general codec option; otherwise the export log says it wasn't recognised.").arg(insp.d.encoder || "")
                    }
                }
            }

            // ---------------- advanced ----------------
            Disclosure {
                label: qsTr("Advanced")
                note: (enc.advancedSet > 0 ? qsTr("%1 set").arg(enc.advancedSet) + " · " : "") + qsTr("%1 more options").arg(enc.opts.length - enc.basic.length)
                open: insp.advancedOpen
                onClicked: insp.advancedOpen = !insp.advancedOpen
            }
            Loader {
                Layout.fillWidth: true
                active: enc.advLoaded
                visible: insp.advancedOpen
                sourceComponent: Component {
                    ColumnLayout {
                        width: parent ? parent.width : 0
                        spacing: Theme.s2

                        SectionHeader { text: qsTr("Rate control and structure"); first: true }
                LText { visible: enc.video; label: qsTr("Max rate (maxrate)"); value: insp.g("maxrate"); placeholder: qsTr("e.g. %1").arg("40M"); check: insp.rateCheck; onCommit: v => insp.sub("global", "maxrate", v) }
                LText { visible: enc.video; label: qsTr("Buffer size (bufsize)"); value: insp.g("bufsize"); placeholder: qsTr("e.g. %1").arg("80M"); check: insp.rateCheck; onCommit: v => insp.sub("global", "bufsize", v) }
                RowLayout {
                    visible: enc.video
                    Layout.fillWidth: true
                    LText { Layout.alignment: Qt.AlignTop; label: qsTr("GOP (g)"); value: insp.g("g"); placeholder: qsTr("auto"); check: insp.intCheck(0); onCommit: v => insp.sub("global", "g", v === "" ? null : parseInt(v)) }
                    LText { Layout.alignment: Qt.AlignTop; label: qsTr("B-frames (bf)"); value: insp.g("bf"); placeholder: qsTr("auto"); check: insp.intCheck(-1); onCommit: v => insp.sub("global", "bf", v === "" ? null : parseInt(v)) }
                }
                RowLayout {
                    Layout.fillWidth: true
                    LText { Layout.alignment: Qt.AlignTop; label: qsTr("Threads"); value: insp.g("threads"); placeholder: qsTr("auto"); check: insp.intCheck(0); onCommit: v => insp.sub("global", "threads", v === "" ? null : parseInt(v)) }
                    LText { Layout.alignment: Qt.AlignTop; visible: !!enc.info.sliceThreads; label: qsTr("Slices"); value: insp.g("slices"); placeholder: qsTr("auto"); check: insp.intCheck(0); onCommit: v => insp.sub("global", "slices", v === "" ? null : parseInt(v)) }
                    LText { Layout.alignment: Qt.AlignTop; visible: enc.video; label: qsTr("Codec tag"); value: insp.g("codecTag"); placeholder: { const e = insp.d.encoder || ""; return e.indexOf("hevc") >= 0 || e.indexOf("265") >= 0 ? "hvc1" : e.indexOf("264") >= 0 ? "avc1" : "" } check: v => v.length <= 4 ? "" : qsTr("At most 4 characters"); onCommit: v => insp.sub("global", "codecTag", v) }
                }
                LSwitch { visible: !!enc.info.experimental; label: qsTr("Allow experimental encoder"); checked: !!insp.d.allowExperimental; onCommit: v => insp.set("allowExperimental", v ? true : null) }

                SectionHeader { text: qsTr("All other options (%1)").arg(enc.opts.length - enc.basic.length) }
                Field { Layout.fillWidth: true; placeholderText: qsTr("Filter options…"); onTextChanged: enc.search = text; Accessible.name: qsTr("Filter options") }
                // A list, not a column of every option: only the rows in view exist, and
                // they are reused while scrolling (some encoders have 150 options).
                ListView {
                    id: optionList
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(contentHeight, 420)
                    visible: count > 0
                    clip: true
                    reuseItems: true
                    spacing: Theme.s2
                    boundsBehavior: Flickable.StopAtBounds
                    model: enc.rest
                    ScrollBar.vertical: ScrollBar { policy: optionList.contentHeight > optionList.height ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff }
                    delegate: OptionField {
                        required property var modelData
                        width: ListView.view.width - 14  // room for the scroll bar
                        option: modelData
                        value: insp.opt(modelData.name)
                        onEdited: v => insp.sub("options", modelData.name, v)
                    }
                }
                Text { visible: optionList.count === 0; text: qsTr("No option matches."); color: Theme.text3; font.pixelSize: Theme.caption }
                RowLayout {
                    Layout.fillWidth: true
                    Field { id: customKey; Layout.preferredWidth: 120; placeholderText: qsTr("option"); font.family: Theme.mono; Accessible.name: qsTr("Option name") }
                    Field { id: customVal; Layout.fillWidth: true; placeholderText: qsTr("value"); font.family: Theme.mono; Accessible.name: qsTr("Option value") }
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
                            Field { Layout.fillWidth: true; text: String(prim.pair[0]); invalid: text.trim() === "" || !isFinite(Number(text)); Accessible.name: prim.modelData[1] + " x"; onEditingFinished: if (!invalid) hdr.setMd(prim.modelData[0], [Number(text), prim.pair[1]]) }
                            Field { Layout.fillWidth: true; text: String(prim.pair[1]); invalid: text.trim() === "" || !isFinite(Number(text)); Accessible.name: prim.modelData[1] + " y"; onEditingFinished: if (!invalid) hdr.setMd(prim.modelData[0], [prim.pair[0], Number(text)]) }
                        }
                    }
                    RowLayout {
                        visible: !!hdr.sd.masteringDisplay
                        Layout.fillWidth: true
                        LText { Layout.alignment: Qt.AlignTop; label: qsTr("Min nits"); value: hdr.md.minLuminance !== undefined ? String(hdr.md.minLuminance) : ""; check: insp.numberCheck; onCommit: v => hdr.setMd("minLuminance", parseFloat(v)) }
                        LText { Layout.alignment: Qt.AlignTop; label: qsTr("Max nits"); value: hdr.md.maxLuminance !== undefined ? String(hdr.md.maxLuminance) : ""; check: insp.numberCheck; onCommit: v => hdr.setMd("maxLuminance", parseFloat(v)) }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        LText { Layout.alignment: Qt.AlignTop; label: qsTr("MaxCLL"); value: hdr.cl.maxCLL !== undefined ? String(hdr.cl.maxCLL) : ""; placeholder: "1000"; check: insp.intCheck(0); onCommit: v => hdr.setSide("contentLight", v === "" ? null : { maxCLL: parseInt(v), maxFALL: hdr.cl.maxFALL || 400 }) }
                        LText { Layout.alignment: Qt.AlignTop; label: qsTr("MaxFALL"); value: hdr.cl.maxFALL !== undefined ? String(hdr.cl.maxFALL) : ""; placeholder: "400"; check: insp.intCheck(0); onCommit: v => hdr.setSide("contentLight", v === "" ? null : { maxCLL: hdr.cl.maxCLL || 1000, maxFALL: parseInt(v) }) }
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
                    Text { id: sendText; x: 8; y: 8; width: parent.width - 16; wrapMode: Text.WrapAnywhere; color: Theme.text2; font.family: Theme.mono; font.pixelSize: Theme.caption; text: insp.advancedOpen ? JSON.stringify(insp.d, null, 2) : "" }
                }
                    }
                }
            }
            Item { height: Theme.s3 }
        }
    }
}
