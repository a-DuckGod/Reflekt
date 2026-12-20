import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// "Describe your export in your own words": the scene assistant's box. The assistant designs a
// custom preset, shown here as an editable draft (name, starting point, sliders, every option,
// with a live size estimate); nothing is saved until "Save preset" (Home) or "Apply" (Quick page).
// The assistant itself (C++ `assistant`) is shared, so a box only follows a conversation it
// started (or a shared one: owner null).
Rectangle {
    id: box
    property bool createsScene: true
    property bool compact: false       // Quick page: one line until it's used
    property var doc                   // the scene to apply to when !createsScene

    readonly property var owner: ApplicationWindow.window ? ApplicationWindow.window.assistantOwner : null
    readonly property bool mine: owner === box || owner === null
    readonly property string st: mine ? assistant.state : "idle"
    property bool expanded: !compact
    property bool consentOpen: false
    property string pending: ""

    function focusInput() { expanded = true; input.forceActiveFocus() }
    function submit(text) {
        const t = (text || "").trim()
        if (t === "") return
        if (!assistant.consentAsked && !assistant.offlineForced) {  // ask once, inline
            pending = t
            consentOpen = true
            return
        }
        ApplicationWindow.window.assistantOwner = box
        assistant.ask(t)
    }
    function decide(online) {
        assistant.onlineEnabled = online
        assistant.consentAsked = true
        consentOpen = false
        const t = pending
        pending = ""
        submit(t)
    }

    // ---- the draft preset ----
    property var draft: ({})
    property string draftName: ""
    property string draftDesc: ""
    property bool draftMore: false
    readonly property bool draftVideo: draft.platform !== "audio-master"
    readonly property bool draftTuning: draftVideo && draft.platform !== "master-intermediate"
    readonly property var preview: st === "done" && draft.platform ? studio.previewQuick(draft) : ({})
    onStChanged: if (st === "done") loadDraft()
    function loadDraft() {
        const r = assistant.result || {}
        draft = Object.assign({}, r.settings || {})
        draftName = r.name || ""
        draftDesc = r.description || ""
        draftMore = false
    }
    function setDraft(key, value) {
        const d = Object.assign({}, draft)
        d[key] = value
        draft = d
    }
    function finish() {
        ApplicationWindow.window.assistantOwner = null
        assistant.reset()
    }
    function saveDraft() {  // a new scene in the library, opened on the Quick page
        const d = draft, name = draftName.trim() || studio.platformNames[d.platform], desc = draftDesc
        finish()
        studio.newQuickScene(d, name, desc)
    }
    function applyDraft() {  // to the scene open on the Quick page
        if (!doc) return
        doc.applyQuick(draft)
        if (doc.name.indexOf(qsTr("New scene")) === 0 && draftName.trim() !== "") doc.name = draftName.trim()
        if (doc.description === "" && draftDesc !== "") doc.description = draftDesc
        finish()
    }

    implicitHeight: col.implicitHeight + 2 * Theme.s4
    radius: Theme.radiusCard
    color: Theme.surfaceSolid
    border.width: input.activeFocus ? 2 : 1
    border.color: input.activeFocus ? Theme.accent : Theme.border
    Behavior on border.color { ColorAnimation { duration: Theme.fast } }

    ColumnLayout {
        id: col
        anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.s4 }
        spacing: Theme.s3

        // ---- header ----
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.s2
            Rectangle {
                width: 28; height: 28; radius: 14
                color: Theme.accentSoft
                Icon { anchors.centerIn: parent; name: "assistant"; size: 14; color: Theme.accentText }
            }
            Text {
                Layout.fillWidth: true
                text: box.st === "question" ? qsTr("One quick question")
                    : box.st === "done" ? (box.createsScene ? qsTr("Your new preset") : qsTr("Suggested settings"))
                    : qsTr("Describe it in your own words")
                color: Theme.text
                font.pixelSize: box.compact ? Theme.body : Theme.title
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            Text {
                visible: box.st === "done" || box.st === "question"
                text: assistant.provider === "offline" ? qsTr("built-in rules") : qsTr("via %1").arg(assistant.provider)
                color: Theme.text3
                font.pixelSize: Theme.caption
            }
            PillButton {
                visible: box.compact && box.st === "idle" && !box.expanded
                compact: true
                kind: "secondary"
                text: qsTr("Describe…")
                onClicked: box.focusInput()
            }
        }

        // ---- idle: the text box and examples ----
        ColumnLayout {
            Layout.fillWidth: true
            visible: box.st === "idle" && box.expanded && !box.consentOpen
            spacing: Theme.s3
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: Math.max(box.compact ? 56 : 76, input.implicitHeight + 16)
                radius: Theme.radiusControl
                color: Theme.dark ? Qt.rgba(1, 1, 1, 0.03) : Qt.rgba(0, 0, 0, 0.02)
                border.width: 1
                border.color: Theme.border
                TextArea {
                    id: input
                    anchors.fill: parent
                    anchors.margins: 2
                    wrapMode: TextEdit.Wrap
                    placeholderText: qsTr("For example: the smallest file that still looks as good as the original on YouTube")
                    placeholderTextColor: Theme.text3
                    color: Theme.text
                    font.pixelSize: Theme.body
                    background: null
                    Keys.onPressed: e => {
                        if ((e.key === Qt.Key_Return || e.key === Qt.Key_Enter) && (e.modifiers & Qt.ControlModifier)) { box.submit(text); e.accepted = true }
                        else if (e.key === Qt.Key_Escape && box.compact && text === "") { box.expanded = false; e.accepted = true }
                    }
                    Accessible.name: qsTr("Describe your export")
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.s2
                Flow {
                    Layout.fillWidth: true
                    spacing: 6
                    Repeater {
                        model: [qsTr("Smallest file that still looks great on YouTube"), qsTr("A small clip for Discord"),
                                qsTr("Archive my gameplay in top quality"), qsTr("Podcast, audio only")]
                        delegate: Rectangle {
                            required property string modelData
                            width: exText.implicitWidth + 20
                            height: 26
                            radius: 13
                            color: exMouse.containsMouse ? Theme.hover : "transparent"
                            border.width: 1
                            border.color: Theme.border
                            Text { id: exText; anchors.centerIn: parent; text: parent.modelData; color: Theme.text2; font.pixelSize: Theme.caption }
                            MouseArea { id: exMouse; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: { input.text = parent.modelData; input.forceActiveFocus() } }
                            Accessible.role: Accessible.Button
                            Accessible.name: modelData
                        }
                    }
                }
                PillButton {
                    Layout.alignment: Qt.AlignBottom
                    kind: "primary"
                    glyph: "send"
                    text: box.createsScene ? qsTr("Create preset") : qsTr("Suggest settings")
                    enabled: input.text.trim() !== ""
                    onClicked: box.submit(input.text)
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Ctrl+Enter")
                }
            }
        }

        // ---- consent, asked once ----
        ColumnLayout {
            Layout.fillWidth: true
            visible: box.consentOpen
            spacing: Theme.s3
            Text {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: Theme.text
                text: qsTr("Reflekt can use a free online AI to understand your description. Only what you type and your graphics card model are sent (to OVHcloud, or Kilo when that is busy), never your files or names. These free services may keep what they receive.")
            }
            RowLayout {
                spacing: Theme.s2
                PillButton { kind: "primary"; text: qsTr("Use online AI"); onClicked: box.decide(true) }
                PillButton { text: qsTr("Built-in rules only"); onClicked: box.decide(false) }
                Text { Layout.fillWidth: true; text: qsTr("You can change this in Settings."); color: Theme.text3; font.pixelSize: Theme.caption; elide: Text.ElideRight }
            }
        }

        // ---- thinking ----
        RowLayout {
            Layout.fillWidth: true
            visible: box.st === "thinking"
            spacing: Theme.s3
            Row {
                spacing: 5
                Repeater {
                    model: 3
                    delegate: Rectangle {
                        required property int index
                        width: 8; height: 8; radius: 4
                        color: Theme.accent
                        opacity: 0.3
                        SequentialAnimation on opacity {
                            running: box.st === "thinking"
                            loops: Animation.Infinite
                            PauseAnimation { duration: index * 160 }
                            NumberAnimation { to: 1; duration: 320 }
                            NumberAnimation { to: 0.3; duration: 320 }
                            PauseAnimation { duration: (2 - index) * 160 }
                        }
                    }
                }
            }
            Text { Layout.fillWidth: true; text: qsTr("Thinking about the best settings for your PC…"); color: Theme.text2; elide: Text.ElideRight }
            PillButton { compact: true; kind: "ghost"; text: qsTr("Cancel"); onClicked: assistant.cancel() }
        }

        // ---- a question ----
        ColumnLayout {
            Layout.fillWidth: true
            visible: box.st === "question"
            spacing: Theme.s3
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; text: assistant.question; color: Theme.text; font.pixelSize: Theme.body }
            Flow {
                Layout.fillWidth: true
                spacing: Theme.s2
                Repeater {
                    model: box.st === "question" ? assistant.options : []
                    delegate: PillButton { required property string modelData; text: modelData; onClicked: assistant.answer(modelData) }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.s2
                Field {
                    id: answerField
                    Layout.fillWidth: true
                    placeholderText: qsTr("Or type your answer")
                    onAccepted: if (text.trim() !== "") { assistant.answer(text); text = "" }
                    Accessible.name: qsTr("Your answer")
                }
                PillButton { kind: "ghost"; text: qsTr("Start over"); onClicked: assistant.reset() }
            }
        }

        // ---- the answer: a draft preset to adjust, then save or apply ----
        ColumnLayout {
            id: draftCol
            Layout.fillWidth: true
            visible: box.st === "done"
            spacing: Theme.s3
            readonly property int labelWidth: 120

            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; text: assistant.explanation; color: Theme.text2; lineHeight: 1.15 }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.s3
                Text { text: qsTr("Name"); color: Theme.text; font.weight: Font.DemiBold; Layout.preferredWidth: draftCol.labelWidth }
                Field {
                    Layout.fillWidth: true
                    text: box.draftName
                    placeholderText: studio.platformNames[box.draft.platform] || ""
                    onTextEdited: box.draftName = text
                    Accessible.name: qsTr("Preset name")
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.s3
                Text { text: qsTr("Starting point"); color: Theme.text; font.weight: Font.DemiBold; Layout.preferredWidth: draftCol.labelWidth }
                BoundComboBox {
                    readonly property var ids: studio.quickPlatforms()
                    Layout.preferredWidth: 240
                    model: ids.map(id => studio.platformNames[id])
                    boundIndex: Math.max(0, ids.indexOf(box.draft.platform))
                    onActivated: index => box.setDraft("platform", ids[index])
                    Accessible.name: qsTr("Starting point")
                }
                Item { Layout.fillWidth: true }
            }
            LabeledSlider {
                visible: box.draftVideo
                Layout.fillWidth: true
                label: qsTr("Quality")
                value: box.draft.quality !== undefined ? box.draft.quality : 80
                valueText: value >= 90 ? qsTr("Looks like the original") : value >= 70 ? qsTr("High") : value >= 40 ? qsTr("Balanced") : qsTr("Small")
                leftText: qsTr("Smaller file")
                rightText: qsTr("Visually lossless")
                enabled: box.draft.codec === "prores" || (draftOptions.targetMB > 0
                         ? !!box.preview.cappedQuality : !(box.draft.videoMbps > 0))
                onMoved: box.setDraft("quality", Math.round(value))
            }
            LabeledSlider {
                visible: box.draftTuning
                Layout.fillWidth: true
                label: qsTr("Speed vs size")
                value: box.draft.speedVsSize !== undefined ? box.draft.speedVsSize : 30
                valueText: value < 30 ? qsTr("Fast export") : value > 70 ? qsTr("Small file, slower") : qsTr("Balanced")
                leftText: qsTr("Fastest export")
                rightText: qsTr("Smallest file")
                enabled: box.draft.codec !== "prores"
                onMoved: box.setDraft("speedVsSize", Math.round(value))
            }

            // every other choice, folded like on the Quick page
            ItemDelegate {
                id: draftMoreToggle
                Layout.fillWidth: true
                implicitHeight: 30
                leftPadding: 0; rightPadding: 0
                background: null
                onClicked: box.draftMore = !box.draftMore
                contentItem: RowLayout {
                    spacing: Theme.s2
                    Icon {
                        name: "chevronRight"; size: 12; color: Theme.text2
                        rotation: box.draftMore ? 90 : 0
                        Behavior on rotation { NumberAnimation { duration: Theme.medium; easing.type: Easing.OutCubic } }
                    }
                    Text { text: qsTr("More options"); color: draftMoreToggle.hovered ? Theme.text : Theme.text2; font.weight: Font.DemiBold }
                    Text { Layout.fillWidth: true; text: box.draftMore ? "" : draftOptions.summary(); elide: Text.ElideRight; color: Theme.text3; font.pixelSize: Theme.caption }
                }
                Accessible.name: qsTr("More options")
                Accessible.role: Accessible.Button
            }
            QuickOptions {
                id: draftOptions
                visible: box.draftMore
                Layout.fillWidth: true
                labelWidth: draftCol.labelWidth
                s: box.draft
                owner: box.st  // a new answer (thinking, then done) closes Custom
                onEdit: (key, value) => box.setDraft(key, value)
            }

            // what it will make, live
            Rectangle {
                Layout.fillWidth: true
                radius: Theme.radiusControl
                color: Theme.accentSoft
                implicitHeight: previewRow.implicitHeight + 16
                RowLayout {
                    id: previewRow
                    anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; leftMargin: 12; rightMargin: 12 }
                    spacing: Theme.s3
                    Icon { name: "info"; size: 14; color: Theme.accentText }
                    Text {
                        text: box.preview.targetSizeMB ? qsTr("At most %1 MB").arg(box.preview.targetSizeMB)
                            : box.preview.mbPerMinute ? qsTr("≈ %1 MB per minute").arg(box.preview.mbPerMinute.toFixed(box.preview.mbPerMinute < 10 ? 1 : 0)) : ""
                        color: Theme.text
                        font.weight: Font.DemiBold
                    }
                    Text {
                        Layout.fillWidth: true
                        text: (box.preview.notes || []).join(" ")
                        color: Theme.text2
                        font.pixelSize: Theme.caption
                        wrapMode: Text.Wrap
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.s2
                PillButton {
                    kind: "primary"
                    glyph: box.createsScene ? "save" : "enter"
                    text: box.createsScene ? qsTr("Save preset") : qsTr("Apply to this scene")
                    onClicked: box.createsScene ? box.saveDraft() : box.applyDraft()
                }
                PillButton { visible: !box.createsScene; glyph: "save"; text: qsTr("Save as new preset"); onClicked: box.saveDraft() }
                PillButton { kind: "ghost"; text: qsTr("Start over"); onClicked: { assistant.reset(); box.focusInput() } }
                Text {
                    Layout.fillWidth: true
                    text: box.createsScene ? qsTr("Nothing is saved until you press Save preset.") : qsTr("Nothing changes until you apply it.")
                    color: Theme.text3
                    font.pixelSize: Theme.caption
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignRight
                }
            }
        }
    }
}
