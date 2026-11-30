import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// "Describe your export in your own words": the scene assistant's box. On Home it creates a
// new scene from the answer; on the Quick page it applies the answer to the open scene.
// The assistant itself (C++ `assistant`) is shared, so a box only follows a conversation it
// started (or a shared one: owner null, e.g. after Home created the scene).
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

    function qualityWords(q) { return q >= 90 ? qsTr("looks like the original") : q >= 70 ? qsTr("high quality") : q >= 40 ? qsTr("balanced quality") : qsTr("small file first") }
    function audioWords(a) { return a === "lossless" ? qsTr("lossless sound") : a === "high" ? qsTr("high-quality sound") : a === "standard" ? qsTr("standard sound") : qsTr("usual sound") }

    Connections {
        target: assistant
        function onResultReady(r) {
            if (box.owner !== box) return
            if (box.createsScene) {
                // The new scene opens on the Quick page; its box shows the explanation.
                ApplicationWindow.window.assistantOwner = null
                studio.newQuickScene(r.settings, r.name, r.description)
                return
            }
            if (!box.doc) return
            box.doc.applyQuick(r.settings)
            if (box.doc.name.indexOf(qsTr("New scene")) === 0 && r.name) box.doc.name = r.name
            if (box.doc.description === "" && r.description) box.doc.description = r.description
            ApplicationWindow.window.assistantOwner = null
        }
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
                text: box.st === "question" ? qsTr("One quick question") : box.st === "done" ? qsTr("Here's what I picked") : qsTr("Describe it in your own words")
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
                    text: box.createsScene ? qsTr("Create scene") : qsTr("Apply")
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
                text: qsTr("Reflekt can use a free online AI to understand your description. Only what you type and your graphics card model are sent (to Pollinations, or Kilo when that is busy), never your files or names. These free services may keep what they receive.")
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

        // ---- the answer ----
        ColumnLayout {
            Layout.fillWidth: true
            visible: box.st === "done"
            spacing: Theme.s3
            readonly property var s: assistant.result.settings || ({})
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; text: assistant.explanation; color: Theme.text; lineHeight: 1.15 }
            Flow {
                Layout.fillWidth: true
                spacing: 6
                readonly property var s: parent.s
                Chip { text: studio.platformNames[parent.s.platform] || ""; visible: text !== ""; tone: Theme.accent; filled: true }
                Chip { text: box.qualityWords(parent.s.quality || 0); visible: parent.s.platform !== "audio-master"; tone: Theme.text2 }
                Chip { text: parent.s.preferHardware ? qsTr("graphics card") : qsTr("processor"); visible: parent.s.platform !== "audio-master" && parent.s.platform !== "master-intermediate"; tone: Theme.text2 }
                Chip { text: box.audioWords(parent.s.audio); visible: parent.s.platform !== "audio-master" && parent.s.platform !== "master-intermediate"; tone: Theme.text2 }
                Chip { text: qsTr("HDR"); visible: !!parent.s.hdr && parent.s.hdr !== "off"; tone: Theme.text2 }
            }
            RowLayout {
                spacing: Theme.s2
                PillButton { text: qsTr("Describe something else"); onClicked: { assistant.reset(); box.focusInput() } }
                Text { Layout.fillWidth: true; text: qsTr("Everything stays adjustable below."); visible: !box.createsScene; color: Theme.text3; font.pixelSize: Theme.caption; elide: Text.ElideRight }
            }
        }
    }
}
