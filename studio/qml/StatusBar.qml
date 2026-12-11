import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// The essentials (problems, size, unsaved) for everyone; FFmpeg build, encoders, revision and
// the library folder only with "Show advanced details".
GlassPanel {
    id: bar
    property var doc
    readonly property bool expert: studio.advancedUi
    implicitHeight: 28
    Rectangle { anchors.top: parent.top; width: parent.width; height: 1; color: Theme.border; visible: !Theme.translucent }

    component Cell: Text {
        color: Theme.text2
        font.pixelSize: Theme.caption
        font.family: Theme.fontFamily
        elide: Text.ElideRight
        verticalAlignment: Text.AlignVCenter
    }
    component Sep: Rectangle { width: 1; height: 14; color: Theme.border }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.s3
        anchors.rightMargin: Theme.s3
        spacing: Theme.s3
        Cell { visible: bar.expert; text: "FFmpeg " + (studio.ffmpeg.version || "–") + " · " + (studio.ffmpeg.license || "") }
        Sep { visible: bar.expert }
        Cell { visible: bar.expert; text: studio.hardwareSummary.join("  ") }
        Sep { visible: bar.expert && !!bar.doc }
        // Problems: an icon and plain words ("No Problems", "2 warnings").
        RowLayout {
            visible: !!bar.doc
            spacing: 5
            readonly property int errors: bar.doc ? bar.doc.errorCount : 0
            readonly property int warnings: bar.doc ? bar.doc.warningCount : 0
            readonly property color tone: errors ? Theme.err : warnings ? Theme.warn : Theme.ok
            Icon { name: parent.errors ? "error" : parent.warnings ? "warning" : "ok"; size: 12; color: parent.tone }
            Cell {
                color: parent.tone
                text: parent.errors ? Theme.countText("error", parent.errors) + (parent.warnings ? " · " + Theme.countText("warning", parent.warnings) : "")
                    : parent.warnings ? Theme.countText("warning", parent.warnings) : qsTr("No Problems")
            }
        }
        Sep { visible: !!bar.doc && (!!bar.doc.estimate.mbPerMinute || !!bar.doc.estimate.targetSizeMB) }
        Cell {
            visible: !!bar.doc && (!!bar.doc.estimate.mbPerMinute || !!bar.doc.estimate.targetSizeMB)
            text: !bar.doc ? "" : bar.doc.estimate.targetSizeMB ? qsTr("≤ %1 MB").arg(bar.doc.estimate.targetSizeMB)
                : bar.doc.estimate.mbPerMinute ? qsTr("≈ %1 MB/min").arg(bar.doc.estimate.mbPerMinute.toFixed(0)) : ""
        }
        Sep { visible: !!bar.doc && (bar.expert || bar.doc.dirty) }
        Cell {
            visible: !!bar.doc && (bar.expert || bar.doc.dirty)
            text: !bar.doc ? "" : bar.expert ? qsTr("rev %1").arg(bar.doc.revision) + (bar.doc.dirty ? " · " + qsTr("unsaved") : "") : qsTr("Unsaved changes")
        }
        Item { Layout.fillWidth: true }
        Cell { visible: bar.expert; text: studio.storeDir; Layout.maximumWidth: 380; elide: Text.ElideMiddle }
    }
}
