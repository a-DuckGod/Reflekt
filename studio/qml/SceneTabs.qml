import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// Open scenes as tabs + Quick/Advanced switch + undo/redo/save.
GlassPanel {
    id: bar
    property var doc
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
                readonly property bool active: index === studio.currentIndex
                height: 34
                anchors.verticalCenter: parent ? parent.verticalCenter : undefined
                // Never wider than the strip: in a narrow window the name shortens with "…" and
                // the close button stays in reach, instead of both sliding under the mode switch.
                // All tabs shrink together to share the strip (never below 84 px; beyond that it scrolls).
                width: Math.min(240, tabLabel.implicitWidth + 56, Math.max(84, (tabs.width - tabs.spacing * (tabs.count - 1)) / Math.max(1, tabs.count)))
                radius: Theme.radiusControl
                color: active ? Theme.surfaceSolid : tabMouse.containsMouse ? Theme.hover : "transparent"
                border.width: active ? 1 : 0
                border.color: Theme.border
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
                    onClicked: mouse => mouse.button === Qt.MiddleButton ? studio.closeDoc(tab.index) : studio.currentIndex = tab.index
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
                    background: Rectangle { radius: 4; color: closeBtn.hovered ? Theme.hover : "transparent" }
                    contentItem: Text { text: closeBtn.text; color: Theme.text2; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter; font: closeBtn.font }
                }
                activeFocusOnTab: true
                Keys.onSpacePressed: studio.currentIndex = tab.index
                Keys.onReturnPressed: studio.currentIndex = tab.index
                Keys.onDeletePressed: studio.closeDoc(tab.index)
                Accessible.role: Accessible.PageTab
                Accessible.name: modelData.name
            }
        }

        // Quick | Advanced
        Row {
            visible: !!bar.doc
            spacing: 0
            Repeater {
                model: [{ p: "quick", t: qsTr("Quick") }, { p: "graph", t: qsTr("Advanced") }]
                delegate: Button {
                    required property var modelData
                    required property int index
                    readonly property bool on: studio.page === modelData.p
                    text: modelData.t
                    height: 30
                    width: bar.width < 820 ? 76 : 92
                    onClicked: studio.page = modelData.p
                    Accessible.name: modelData.t
                    background: Rectangle {
                        radius: Theme.radiusControl
                        color: parent.on ? Theme.accent : parent.hovered ? Theme.hover : Theme.surfaceSolid
                        border.width: 1
                        border.color: parent.on ? Theme.accent : Theme.border
                    }
                    contentItem: Text { text: parent.text; color: parent.on ? Theme.textOnAccent : Theme.text; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter; font.weight: Font.DemiBold }
                }
            }
        }

        Rectangle { width: 1; height: 24; color: Theme.border; visible: !!bar.doc }

        PillButton {
            kind: "ghost"; compact: true
            visible: !!bar.doc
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
            visible: !!bar.doc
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
            visible: !!bar.doc
            enabled: !!bar.doc && bar.doc.dirty && !bar.doc.readOnly
            text: bar.doc && !bar.doc.dirty ? qsTr("Saved") : qsTr("Save")
            onClicked: bar.doc.save()
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Save to the shared scene library (Ctrl+S). Premiere and Media Encoder see it immediately.")
        }
    }
    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border; visible: !Theme.translucent }
}
