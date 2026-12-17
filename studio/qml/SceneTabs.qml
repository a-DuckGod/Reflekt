import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// Open scenes as tabs + Quick/Advanced switch + undo/redo/save.
GlassPanel {
    id: bar
    property var doc
    // the scene controls apply to the page showing the scene, not Home or the tools
    readonly property bool onDoc: !!doc && (studio.page === "quick" || studio.page === "graph")
    implicitHeight: 52

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.s3
        anchors.rightMargin: Theme.s3
        spacing: Theme.s2

        ListView {
            id: tabs
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumWidth: 120
            orientation: ListView.Horizontal
            boundsBehavior: Flickable.StopAtBounds
            onCurrentIndexChanged: positionViewAtIndex(currentIndex, ListView.Contain)
            currentIndex: studio.currentIndex
            spacing: Theme.s1
            clip: true
            model: studio.docs
            delegate: Rectangle {
                id: tab
                required property var modelData
                required property int index
                // Selected only while its scene is on screen: on Home or a tool page no tab looks open.
                readonly property bool active: index === studio.currentIndex && bar.onDoc
                height: 34
                anchors.verticalCenter: parent ? parent.verticalCenter : undefined
                // Never wider than the strip: in a narrow window the name shortens with "…" and
                // the close button stays in reach, instead of both sliding under the mode switch.
                // All tabs shrink together to share the strip (never below 84 px; beyond that it scrolls).
                width: Math.min(240, tabLabel.implicitWidth + 56, Math.max(84, (tabs.width - tabs.spacing * (tabs.count - 1)) / Math.max(1, tabs.count)))
                radius: Theme.radiusControl
                // Every tab has a faint fill and edge at rest, so it reads as a tab and not as loose
                // text; the open one is solid, with a stronger edge and an accent line under the name.
                color: active ? Theme.surfaceSolid : tabMouse.containsMouse ? Theme.border : Theme.hover
                border.width: 1
                border.color: active ? Theme.borderStrong : Theme.border
                Rectangle {
                    visible: tab.active
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 3
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: parent.width - 20
                    height: 2
                    radius: 1
                    color: Theme.accent
                }
                Text {
                    id: tabLabel
                    anchors.left: parent.left; anchors.leftMargin: 12
                    anchors.right: closeBtn.left; anchors.rightMargin: 4
                    anchors.verticalCenter: parent.verticalCenter
                    text: tab.modelData.name + (tab.modelData.dirty ? "  •" : "")
                    elide: Text.ElideRight
                    color: tab.active ? Theme.text : Theme.text2
                    font.weight: tab.active ? Font.DemiBold : Font.Normal
                }
                MouseArea {
                    id: tabMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.MiddleButton
                    onClicked: mouse => mouse.button === Qt.MiddleButton ? studio.closeDoc(tab.index)
                                                                     : studio.showDoc(tab.index)
                }
                ToolButton {
                    id: closeBtn
                    anchors.right: parent.right; anchors.rightMargin: 4
                    anchors.verticalCenter: parent.verticalCenter
                    width: 22; height: 22
                    text: "×"
                    font.pixelSize: 15
                    onClicked: studio.closeDoc(tab.index)
                    Accessible.name: qsTr("Close %1").arg(tab.modelData.name)
                    background: Rectangle { radius: 11; color: closeBtn.hovered ? Theme.hover : "transparent" }
                    contentItem: Icon { name: "close"; size: 9; color: closeBtn.hovered ? Theme.text : Theme.text2 }
                }
                activeFocusOnTab: true
                Keys.onSpacePressed: studio.showDoc(tab.index)
                Keys.onReturnPressed: studio.showDoc(tab.index)
                Keys.onDeletePressed: studio.closeDoc(tab.index)
                Accessible.role: Accessible.PageTab
                Accessible.name: modelData.name
            }
        }

        // Quick | Advanced: room on both sides so it reads as its own control, not one more tab
        SegmentedControl {
            visible: bar.onDoc
            Layout.leftMargin: Theme.s3
            Layout.rightMargin: Theme.s2
            options: [{ value: "quick", text: qsTr("Quick"), glyph: bar.width < 820 ? "" : "quick" },
                      { value: "graph", text: qsTr("Advanced"), glyph: bar.width < 820 ? "" : "graph" }]
            current: studio.page
            onPicked: value => studio.page = value
            Accessible.name: qsTr("Editing mode")
        }

        // The scene's details (name, description, checks) beside the Quick page, on demand.
        PillButton {
            readonly property var win: ApplicationWindow.window
            visible: bar.onDoc && studio.page === "quick" && !studio.advancedUi
            kind: win && win.detailsOpen ? "primary" : "ghost"
            compact: true
            glyph: "info"
            iconOnly: bar.width < 820
            text: qsTr("Details")
            onClicked: win.detailsOpen = !win.detailsOpen
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Name, description and checks (Ctrl+I)")
        }

        Rectangle { width: 1; height: 24; color: Theme.border; visible: bar.onDoc; Layout.rightMargin: Theme.s1 }

        PillButton {
            kind: "ghost"; compact: true
            visible: bar.onDoc
            enabled: !!bar.doc && bar.doc.canUndo
            glyph: "undo"
            iconOnly: bar.width < 820
            text: qsTr("Undo")
            ToolTip.visible: hovered && enabled
            ToolTip.text: bar.doc ? qsTr("Undo %1 (Ctrl+Z)").arg(bar.doc.undoText) : ""
            onClicked: bar.doc.undo()
        }
        PillButton {
            kind: "ghost"; compact: true
            visible: bar.onDoc
            enabled: !!bar.doc && bar.doc.canRedo
            glyph: "redo"
            iconOnly: bar.width < 820
            text: qsTr("Redo")
            ToolTip.visible: hovered && enabled
            ToolTip.text: bar.doc ? qsTr("Redo %1 (Ctrl+Y)").arg(bar.doc.redoText) : ""
            onClicked: bar.doc.redo()
        }
        PillButton {
            kind: "primary"; compact: true
            visible: bar.onDoc
            enabled: !!bar.doc && bar.doc.dirty && !bar.doc.readOnly
            text: bar.doc && !bar.doc.dirty ? qsTr("Saved") : qsTr("Save")
            onClicked: bar.doc.save()
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Save to the shared scene library (Ctrl+S). Premiere and Media Encoder see it immediately.")
        }
    }
    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border; visible: !Theme.translucent }
}
