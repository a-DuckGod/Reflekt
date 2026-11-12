import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

GlassPanel {
    id: bar
    property var doc
    implicitHeight: 28
    radius: Theme.translucent ? 10 : 0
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
        Cell { text: "FFmpeg " + (studio.ffmpeg.version || "–") + " · " + (studio.ffmpeg.license || "") }
        Sep { }
        Cell { text: studio.hardwareSummary.join("  ") }
        Sep { visible: !!bar.doc }
        Cell {
            visible: !!bar.doc
            text: bar.doc ? (bar.doc.errorCount ? qsTr("✖ %n error(s)", "", bar.doc.errorCount) + "  " : "")
                          + (bar.doc.warningCount ? qsTr("⚠ %n warning(s)", "", bar.doc.warningCount) : (bar.doc.errorCount ? "" : qsTr("✓ no problems"))) : ""
            color: bar.doc && bar.doc.errorCount ? Theme.err : bar.doc && bar.doc.warningCount ? Theme.warn : Theme.ok
        }
        Sep { visible: !!bar.doc && !!bar.doc.estimate.mbPerMinute }
        Cell { visible: !!bar.doc && !!bar.doc.estimate.mbPerMinute; text: bar.doc && bar.doc.estimate.mbPerMinute ? qsTr("≈ %1 MB/min").arg(bar.doc.estimate.mbPerMinute.toFixed(0)) : "" }
        Sep { visible: !!bar.doc }
        Cell { visible: !!bar.doc; text: bar.doc ? qsTr("rev %1").arg(bar.doc.revision) + (bar.doc.dirty ? " · " + qsTr("unsaved") : "") : "" }
        Item { Layout.fillWidth: true }
        Cell { text: studio.storeDir; Layout.maximumWidth: 380; elide: Text.ElideMiddle }
    }
}
