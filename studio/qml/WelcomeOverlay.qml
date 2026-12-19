import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// The first-run introduction: three short steps, skippable at every step (Esc too), never
// shown again once closed. Settings and the command palette can bring it back.
Popup {
    id: wel
    property int step: 0
    property string choice: "describe"   // describe | quick | presets
    signal finished(string choice)       // "" when skipped

    function openAt(s) { step = s || 0; open() }
    function skip() { studio.welcomeSeen = true; close(); finished("") }
    function done() { studio.welcomeSeen = true; close(); finished(choice) }

    parent: Overlay.overlay
    x: Math.round((parent.width - width) / 2)
    y: Math.round((parent.height - height) / 2)
    width: Math.min(620, parent.width - 48)
    padding: 0
    modal: true
    focus: true
    dim: true
    closePolicy: Popup.CloseOnEscape
    onClosed: if (!studio.welcomeSeen) studio.welcomeSeen = true  // Esc counts as skip
    Overlay.modal: Rectangle { color: Theme.dark ? Qt.rgba(0, 0, 0, 0.45) : Qt.rgba(20 / 255, 22 / 255, 40 / 255, 0.25) }

    enter: Transition {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.medium }
        NumberAnimation { property: "scale"; from: 0.97; to: 1; duration: Theme.medium; easing.type: Theme.ease }
    }
    exit: Transition { NumberAnimation { property: "opacity"; to: 0; duration: Theme.fast } }

    background: Rectangle {
        radius: Theme.radiusPanel
        color: Theme.surfaceRaised
        border.width: 1
        border.color: Theme.borderStrong
        Rectangle {  // soft shadow ring
            z: -1
            anchors.fill: parent
            anchors.margins: -1
            radius: parent.radius + 1
            color: "transparent"
            border.width: 8
            border.color: Theme.shadow
            opacity: 0.6
        }
    }

    readonly property var gpus: (studio.system.gpus || []).filter(g => g.vendor === "NVIDIA" || g.vendor === "AMD" || g.vendor === "Intel")
    readonly property bool hasGpuEncoder: studio.hardwareSummary.some(s => s.indexOf("–") < 0)
    readonly property string hardwareLine: {
        if (gpus.length > 0 && hasGpuEncoder)
            return qsTr("Your %1 can speed up exports, and Reflekt will use it for you.").arg(gpus[0].name)
        if (gpus.length > 0)
            return qsTr("Reflekt found your %1. Exports will use the processor, which works everywhere.").arg(gpus[0].name)
        return qsTr("Exports will use the processor, which works on every PC.")
    }

    contentItem: ColumnLayout {
        spacing: 0

        // ---- top: skip ----
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.s4
            Layout.bottomMargin: 0
            Text { text: qsTr("Step %1 of 3").arg(wel.step + 1); color: Theme.text3; font.pixelSize: Theme.caption; Layout.fillWidth: true }
            PillButton { kind: "ghost"; compact: true; text: qsTr("Skip"); onClicked: wel.skip() }
        }

        StackLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.s8
            Layout.rightMargin: Theme.s8
            Layout.topMargin: Theme.s2
            currentIndex: wel.step
            Layout.preferredHeight: 300

            // 1: hello
            ColumnLayout {
                spacing: Theme.s4
                AppLogo { size: 64; Layout.alignment: Qt.AlignHCenter; Layout.topMargin: Theme.s4 }
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: qsTr("Welcome to Reflekt Studio")
                    color: Theme.text
                    font.pixelSize: 26
                    font.family: Theme.fontDisplay
                    font.weight: Font.DemiBold
                    wrapMode: Text.Wrap
                }
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    color: Theme.text2
                    font.pixelSize: 15
                    lineHeight: 1.15
                    text: qsTr("Reflekt makes the export settings for your Premiere videos. Tell it where your video is going and it takes care of the technical parts.")
                }
                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.maximumWidth: parent.width
                    implicitWidth: hwRow.implicitWidth + 2 * Theme.s4
                    implicitHeight: hwRow.implicitHeight + 2 * Theme.s3
                    radius: Theme.radiusCard
                    color: Theme.accentSoft
                    RowLayout {
                        id: hwRow
                        anchors.centerIn: parent
                        width: Math.min(implicitWidth, parent.parent.width - 2 * Theme.s4)
                        spacing: Theme.s2
                        Icon { name: "assistant"; size: 14; color: Theme.accentText }
                        Text { Layout.fillWidth: true; text: wel.hardwareLine; color: Theme.text; wrapMode: Text.Wrap }
                    }
                }
                Item { Layout.fillHeight: true }
            }

            // 2: ways to start
            ColumnLayout {
                spacing: Theme.s3
                Text { Layout.fillWidth: true; text: qsTr("Three easy ways to start"); color: Theme.text; font.pixelSize: 22; font.family: Theme.fontDisplay; font.weight: Font.DemiBold; wrapMode: Text.Wrap }
                Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text2; text: qsTr("Pick the one that sounds like you. You can always use the others later.") }
                Repeater {
                    model: [
                        { v: "describe", glyph: "assistant", t: qsTr("Describe it"), d: qsTr("Say what you want in your own words, and the assistant picks the settings.") },
                        { v: "quick", glyph: "quick", t: qsTr("Pick where it's going"), d: qsTr("YouTube, Discord, Shorts… then adjust quality with two sliders.") },
                        { v: "presets", glyph: "library", t: qsTr("Start from a preset"), d: qsTr("Ready-made scenes for common jobs.") }
                    ]
                    delegate: Rectangle {
                        id: opt
                        required property var modelData
                        readonly property bool on: wel.choice === modelData.v
                        Layout.fillWidth: true
                        implicitHeight: optRow.implicitHeight + 2 * Theme.s3
                        radius: Theme.radiusCard
                        color: on ? Theme.accentSoftSolid : optMouse.containsMouse ? Theme.hoverSolid : Theme.surfaceSolid
                        border.width: on ? 2 : 1
                        border.color: on ? Theme.accent : Theme.border
                        RowLayout {
                            id: optRow
                            anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; leftMargin: Theme.s4; rightMargin: Theme.s4 }
                            spacing: Theme.s3
                            Icon { name: opt.modelData.glyph; size: 18; color: opt.on ? Theme.accentText : Theme.text2 }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text { Layout.fillWidth: true; text: opt.modelData.t; color: Theme.text; font.weight: Font.DemiBold; elide: Text.ElideRight }
                                Text { Layout.fillWidth: true; text: opt.modelData.d; color: Theme.text2; font.pixelSize: Theme.caption; wrapMode: Text.Wrap }
                            }
                        }
                        MouseArea { id: optMouse; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: wel.choice = opt.modelData.v; onDoubleClicked: { wel.choice = opt.modelData.v; wel.step = 2 } }
                        Accessible.role: Accessible.RadioButton
                        Accessible.name: modelData.t
                        Accessible.checked: on
                    }
                }
                Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text3; font.pixelSize: Theme.caption; text: qsTr("Advanced mode, with the full node graph, is always one click away at the top.") }
                Item { Layout.fillHeight: true }
            }

            // 3: make it yours
            ColumnLayout {
                spacing: Theme.s4
                Text { Layout.fillWidth: true; text: qsTr("Make it yours"); color: Theme.text; font.pixelSize: 22; font.family: Theme.fontDisplay; font.weight: Font.DemiBold }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.s3
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text { text: qsTr("Look"); color: Theme.text; font.weight: Font.DemiBold }
                        Text { Layout.fillWidth: true; text: qsTr("Light, dark, or the same as Windows."); color: Theme.text2; font.pixelSize: Theme.caption; wrapMode: Text.Wrap }
                    }
                    SegmentedControl {
                        compact: true
                        options: [{ value: "system", text: qsTr("System") }, { value: "light", text: qsTr("Light") }, { value: "dark", text: qsTr("Dark") }]
                        current: studio.theme
                        onPicked: value => studio.theme = value
                        Accessible.name: qsTr("Theme")
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.s3
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text { text: qsTr("Free online AI for the assistant"); color: Theme.text; font.weight: Font.DemiBold }
                        Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text2; font.pixelSize: Theme.caption
                               text: qsTr("Understands any description. Only what you type and your graphics card model are sent to a free service (Pollinations or Kilo), never your files. Off: built-in rules that work offline.") }
                    }
                    ToggleSwitch {
                        checked: assistant.onlineEnabled
                        enabled: !assistant.offlineForced
                        onToggled: { assistant.onlineEnabled = checked; assistant.consentAsked = true }
                        Accessible.name: qsTr("Free online AI for the assistant")
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.s3
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text { text: qsTr("Show advanced details"); color: Theme.text; font.weight: Font.DemiBold }
                        Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text2; font.pixelSize: Theme.caption
                               text: qsTr("Version numbers, the scene's JSON, FFmpeg details and testing tools. Off keeps things simple; nothing is removed.") }
                    }
                    ToggleSwitch {
                        checked: studio.advancedUi
                        onToggled: studio.advancedUi = checked
                        Accessible.name: qsTr("Show advanced details")
                    }
                }
                Item { Layout.fillHeight: true }
            }
        }

        // ---- bottom: dots and buttons ----
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.s6
            Layout.topMargin: Theme.s2
            spacing: Theme.s2
            Row {
                spacing: 6
                Repeater {
                    model: 3
                    delegate: Rectangle {
                        required property int index
                        width: index === wel.step ? 18 : 6; height: 6; radius: 3
                        color: index === wel.step ? Theme.accent : Theme.borderStrong
                        Behavior on width { NumberAnimation { duration: Theme.medium; easing.type: Theme.ease } }
                    }
                }
            }
            Item { Layout.fillWidth: true }
            PillButton { visible: wel.step > 0; kind: "ghost"; text: qsTr("Back"); onClicked: wel.step-- }
            PillButton {
                kind: "primary"
                text: wel.step < 2 ? qsTr("Next") : qsTr("Let's go")
                onClicked: wel.step < 2 ? wel.step++ : wel.done()
            }
        }
    }
}
