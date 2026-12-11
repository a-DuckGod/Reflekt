import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// One file in the queue.
Rectangle {
    id: row
    required property int jobId
    required property string fileName
    required property string source
    required property string sceneId
    required property string origin
    required property string info
    required property string stateName
    required property string output
    required property double progress
    required property double fps
    required property int pass
    required property int passes
    required property bool gpuDecode
    required property double bytes
    required property string error
    required property int eta

    readonly property bool editable: stateName === "pending" || stateName === "probing"
    readonly property color tone: stateName === "done" ? Theme.ok : stateName === "failed" ? Theme.err
                                : stateName === "running" ? Theme.accent : stateName === "cancelled" ? Theme.warn : Theme.text2

    implicitHeight: col.implicitHeight + 2 * Theme.s3
    radius: Theme.radiusCard
    color: Theme.surfaceSolid
    border.width: 1
    border.color: Theme.border
    Accessible.role: Accessible.ListItem
    Accessible.name: fileName + ", " + stateText.text

    function fmtTime(s) {
        if (s < 0) return ""
        const m = Math.floor(s / 60), sec = s % 60
        return m > 0 ? qsTr("%1 min %2 s").arg(m).arg(sec) : qsTr("%1 s").arg(sec)
    }
    function fmtBytes(b) { return b > 1e9 ? (b / 1e9).toFixed(2) + " GB" : (b / 1e6).toFixed(1) + " MB" }

    ColumnLayout {
        id: col
        anchors.fill: parent
        anchors.margins: Theme.s3
        spacing: Theme.s1

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.s2
            Chip {
                id: stateText
                tone: row.tone
                filled: true
                glyph: row.stateName === "done" ? "✓" : row.stateName === "failed" ? "✖" : row.stateName === "running" ? "▶" : ""
                text: ({ probing: qsTr("reading"), pending: qsTr("waiting"), running: qsTr("encoding"), done: qsTr("done"),
                         failed: qsTr("failed"), cancelled: qsTr("cancelled") })[row.stateName] || row.stateName
            }
            Text { Layout.fillWidth: true; text: row.fileName; color: Theme.text; font.weight: Font.DemiBold; elide: Text.ElideMiddle
                   ToolTip.visible: nameHover.hovered; ToolTip.text: row.source; HoverHandler { id: nameHover } }
            Chip { visible: row.origin !== ""; text: qsTr("watch folder"); tone: Theme.data }
            BoundComboBox {
                Layout.preferredWidth: 280
                enabled: row.editable
                model: app.scenes.map(s => s.name)
                boundIndex: app.scenes.findIndex(s => s.id === row.sceneId)
                displayText: currentIndex >= 0 ? currentText : qsTr("(scene missing)")
                onActivated: i => app.setJobScene(row.jobId, app.scenes[i].id)
                Accessible.name: qsTr("Scene for %1").arg(row.fileName)
            }
            PillButton { compact: true; kind: "ghost"; visible: row.stateName === "running" || row.editable; text: qsTr("Cancel"); onClicked: app.cancelJob(row.jobId) }
            PillButton { compact: true; kind: "ghost"; visible: row.stateName === "failed" || row.stateName === "cancelled"; text: qsTr("Retry"); onClicked: app.retryJob(row.jobId) }
            PillButton { compact: true; kind: "ghost"; visible: row.stateName === "done"; text: qsTr("Show"); onClicked: app.revealOutput(row.jobId) }
            PillButton { compact: true; kind: "ghost"; visible: row.stateName !== "running"; text: "×"; onClicked: app.removeJob(row.jobId); Accessible.name: qsTr("Remove %1").arg(row.fileName) }
        }
        Text { Layout.fillWidth: true; text: row.info; color: Theme.text2; font.pixelSize: Theme.caption; elide: Text.ElideRight; visible: text !== "" }

        RowLayout {
            Layout.fillWidth: true
            visible: row.stateName === "running" || row.stateName === "done"
            spacing: Theme.s2
            Rectangle {
                Layout.fillWidth: true
                height: 6
                radius: 3
                color: Theme.border
                Rectangle { width: parent.width * Math.max(0, Math.min(1, row.progress)); height: parent.height; radius: 3; color: row.stateName === "done" ? Theme.ok : Theme.accent
                    Behavior on width { NumberAnimation { duration: 200 } } }
                Accessible.role: Accessible.ProgressBar
                Accessible.name: qsTr("%1 percent").arg(Math.round(row.progress * 100))
            }
            Text {
                color: Theme.text2
                font.pixelSize: Theme.caption
                // fps only means something for video (audio-only files report 0)
                readonly property string speed: row.fps > 0 ? qsTr("%1 fps").arg(row.fps.toFixed(0)) : ""
                // A size limit with x264/x265 encodes twice: the first pass only measures.
                readonly property string passText: row.passes > 1 && row.stateName === "running" ? qsTr("Pass %1 of %2").arg(row.pass).arg(row.passes) : ""
                readonly property string gpuText: row.gpuDecode && row.stateName === "running" ? qsTr("GPU decoding") : ""
                text: row.stateName === "done" ? [row.fmtBytes(row.bytes), speed].filter(s => s !== "").join(" · ")
                                               : [passText, Math.round(row.progress * 100) + "%", speed, gpuText,
                                                  qsTr("%1 left").arg(row.eta >= 0 ? row.fmtTime(row.eta) : "…")].filter(s => s !== "").join(" · ")
            }
        }
        Text {
            Layout.fillWidth: true
            visible: row.output !== "" && row.stateName !== "failed"
            text: "→ " + row.output
            color: Theme.text3
            font.family: Theme.mono
            font.pixelSize: 11
            elide: Text.ElideMiddle
        }
        RowLayout {
            Layout.fillWidth: true
            visible: row.error !== ""
            Text { Layout.fillWidth: true; text: row.error; color: Theme.err; wrapMode: Text.Wrap; font.pixelSize: Theme.caption }
            PillButton { compact: true; kind: "ghost"; text: qsTr("Copy"); onClicked: app.copyText(row.error) }
        }
    }
}
