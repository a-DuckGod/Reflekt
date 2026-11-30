import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// One AVOption as a typed control. Values are strings (exactly what FFmpeg gets);
// an empty string means "not set" (FFmpeg's default applies).
ColumnLayout {
    id: f
    property var option          // {name, type, help, default, min, max, choices[]}
    property string value: ""    // current value, "" = default
    signal edited(string value)
    spacing: 2

    readonly property bool isSet: value !== ""
    readonly property string type: option.type
    readonly property var choices: option.choices || []
    readonly property bool isBool: type === "bool"
    readonly property bool isChoice: choices.length > 0 && type !== "flags"
    readonly property bool isInt: type === "int" || type === "int64" || type === "uint" || type === "uint64"
    readonly property bool sliderable: isInt && !isChoice && option.max !== undefined && option.min !== undefined
                                       && option.max - option.min > 0 && option.max - option.min <= 1000
    readonly property bool isNumber: isInt || type === "float" || type === "double"
    // What is being typed right now (the text control reports it); checked as it changes.
    property string draft: value
    onValueChanged: draft = value
    readonly property string problem: check(draft)

    // "" when FFmpeg will take `v` for this option, else what is wrong with it. Numbers may
    // carry FFmpeg's size suffixes (5M, 192k); a list option takes only its own names.
    function check(v) {
        if (v === "") return ""
        if (isChoice) return choices.some(c => c.name === v || String(c.value) === v) ? "" : qsTr("\"%1\" isn't one of this encoder's values for %2").arg(v).arg(option.name)
        if (!isNumber) return ""
        const m = /^([-+]?\d+(?:\.\d+)?)([kKmMgG]?)$/.exec(v.trim())
        if (!m) return qsTr("Expects a number")
        const x = Number(m[1]) * ({ "": 1, k: 1e3, m: 1e6, g: 1e9 })[m[2].toLowerCase()]
        if (isInt && !Number.isInteger(x)) return qsTr("Expects a whole number")
        const lo = option.min, hi = option.max
        const bounded = lo !== undefined && hi !== undefined && Math.abs(lo) < 1e12 && Math.abs(hi) < 1e12
        if (bounded && (x < lo || x > hi)) return qsTr("Allowed: %1 to %2").arg(lo).arg(hi)
        return ""
    }

    readonly property string defaultText: {
        if (option.default === undefined) return ""
        if (isChoice) { for (const c of choices) if (c.value === option.default) return c.name }
        if (isBool) return option.default ? "on" : "off"
        return String(option.default)
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.s1
        Text {
            text: f.option.name
            color: f.isSet ? Theme.text : Theme.text2
            font.weight: f.isSet ? Font.DemiBold : Font.Normal
            font.family: Theme.mono
            font.pixelSize: Theme.caption
            Layout.fillWidth: true
            elide: Text.ElideRight
        }
        Text { text: f.isSet ? "" : qsTr("default %1").arg(f.defaultText); color: Theme.text3; font.pixelSize: Theme.caption; visible: f.defaultText !== "" }
        ToolButton {
            visible: f.isSet
            text: "↺"
            implicitWidth: 22; implicitHeight: 20
            onClicked: f.edited("")
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Reset to default")
            Accessible.name: qsTr("Reset %1").arg(f.option.name)
        }
    }

    Loader {
        Layout.fillWidth: true
        sourceComponent: f.isBool ? boolC : f.isChoice ? choiceC : f.sliderable ? sliderC : textC
    }
    Text {
        Layout.fillWidth: true
        visible: f.problem !== ""
        text: f.problem
        wrapMode: Text.Wrap
        color: Theme.err
        font.pixelSize: Theme.caption
        Accessible.role: Accessible.AlertMessage
    }
    Text {
        Layout.fillWidth: true
        text: f.option.help || ""
        visible: text !== "" && f.problem === ""
        wrapMode: Text.Wrap
        color: Theme.text3
        font.pixelSize: Theme.caption
        maximumLineCount: 2
        elide: Text.ElideRight
    }

    Component {
        id: boolC
        Item {  // keeps the switch left-aligned (the Loader stretches its item)
            implicitHeight: sw.implicitHeight
            ToggleSwitch {
                id: sw
                checked: f.isSet ? (f.value === "1" || f.value === "true") : !!f.option.default
                onToggled: f.edited(checked ? "1" : "0")
                Accessible.name: f.option.name
            }
        }
    }
    Component {
        id: choiceC
        BoundComboBox {
            model: [qsTr("(default)")].concat(f.choices.map(c => c.name))
            boundIndex: { if (!f.isSet) return 0; const i = f.choices.findIndex(c => c.name === f.value || String(c.value) === f.value); return i >= 0 ? i + 1 : 0 }
            onActivated: index => f.edited(index === 0 ? "" : f.choices[index - 1].name)
            Accessible.name: f.option.name
        }
    }
    Component {
        id: sliderC
        RowLayout {
            spacing: Theme.s2
            Slider {
                id: s
                Layout.fillWidth: true
                from: f.option.min; to: f.option.max; stepSize: 1
                value: f.isSet ? Number(f.value) : (f.option.default !== undefined ? f.option.default : f.option.min)
                onMoved: f.edited(String(Math.round(value)))
                Accessible.name: f.option.name
            }
            Field {
                Layout.preferredWidth: 64
                text: f.isSet ? f.value : ""
                placeholderText: f.defaultText
                validator: IntValidator { bottom: f.option.min; top: f.option.max }
                onEditingFinished: f.edited(text)
            }
        }
    }
    Component {
        id: textC
        Field {
            text: f.value
            placeholderText: f.defaultText !== "" ? f.defaultText : qsTr("not set")
            invalid: f.problem !== ""
            onTextChanged: f.draft = text
            // A value FFmpeg would refuse stays in the box, marked, and out of the scene.
            onEditingFinished: if (text !== f.value && f.check(text) === "") f.edited(text)
            Accessible.name: f.option.name
        }
    }
}
