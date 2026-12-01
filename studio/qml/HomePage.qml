import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// Home: what you see with no scene open (and from the sidebar's Home). Three easy starts:
// describe it to the assistant, pick where the video goes, or reopen a recent scene.
Item {
    id: page
    property alias assistantBox: assistantBox

    readonly property var platformHints: ({
        "youtube": qsTr("Uploads that keep their detail"),
        "twitch-archive": qsTr("Save streams and VODs"),
        "discord": qsTr("Small files for chats"),
        "vertical-shorts": qsTr("Vertical 9:16 clips"),
        "gameplay-archive": qsTr("Keep recordings in top quality"),
        "master-intermediate": qsTr("Masters for more editing"),
        "audio-master": qsTr("Just the sound, lossless")
    })
    readonly property string greeting: {
        const h = new Date().getHours()
        return h < 5 ? qsTr("Working late?") : h < 12 ? qsTr("Good morning") : h < 18 ? qsTr("Good afternoon") : qsTr("Good evening")
    }

    ScrollView {
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            width: Math.min(parent.width - 2 * Theme.s6, 760)
            x: Math.round((parent.width - width) / 2)
            spacing: Theme.s6

            Item { implicitHeight: Theme.s4 }

            // ---- greeting ----
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.s1
                RowLayout {
                    spacing: Theme.s3
                    AppLogo { size: 36 }
                    Text {
                        text: page.greeting
                        color: Theme.text
                        font.pixelSize: 28
                        font.family: Theme.fontDisplay
                        font.weight: Font.DemiBold
                    }
                }
                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: Theme.text2
                    text: qsTr("What are you exporting today? Tell Reflekt in your own words, or pick where the video is going.")
                }
            }

            AssistantBox {
                id: assistantBox
                Layout.fillWidth: true
                createsScene: true
            }

            // ---- where it goes ----
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.s3
                Text { text: qsTr("Or pick where it's going"); color: Theme.text; font.pixelSize: Theme.title; font.weight: Font.DemiBold }
                GridLayout {
                    Layout.fillWidth: true
                    columns: width > 640 ? 3 : 2
                    columnSpacing: Theme.s2
                    rowSpacing: Theme.s2
                    Repeater {
                        model: studio.quickPlatforms()
                        delegate: Rectangle {
                            id: tile
                            required property string modelData
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            implicitHeight: 62
                            radius: Theme.radiusCard
                            color: tileMouse.pressed ? Theme.pressedSolid : tileMouse.containsMouse ? Theme.hoverSolid : Theme.surfaceSolid
                            border.width: 1
                            border.color: tileMouse.containsMouse ? Theme.borderStrong : Theme.border
                            Behavior on color { ColorAnimation { duration: Theme.fast } }
                            ColumnLayout {
                                anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; leftMargin: Theme.s4; rightMargin: Theme.s3 }
                                spacing: 2
                                Text { Layout.fillWidth: true; text: studio.platformNames[tile.modelData] || tile.modelData; color: Theme.text; font.weight: Font.DemiBold; elide: Text.ElideRight }
                                Text { Layout.fillWidth: true; text: page.platformHints[tile.modelData] || ""; color: Theme.text2; font.pixelSize: Theme.caption; elide: Text.ElideRight }
                            }
                            MouseArea {
                                id: tileMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: studio.newQuickScene({ platform: tile.modelData }, studio.platformNames[tile.modelData], "")
                            }
                            activeFocusOnTab: true
                            Keys.onReturnPressed: studio.newQuickScene({ platform: modelData }, studio.platformNames[modelData], "")
                            Keys.onSpacePressed: studio.newQuickScene({ platform: modelData }, studio.platformNames[modelData], "")
                            Accessible.role: Accessible.Button
                            Accessible.name: (studio.platformNames[modelData] || modelData) + ", " + (page.platformHints[modelData] || "")
                        }
                    }
                }
            }

            // ---- recent ----
            ColumnLayout {
                Layout.fillWidth: true
                visible: studio.scenes.length > 0
                spacing: Theme.s2
                RowLayout {
                    Layout.fillWidth: true
                    Text { Layout.fillWidth: true; text: qsTr("Your scenes"); color: Theme.text; font.pixelSize: Theme.title; font.weight: Font.DemiBold }
                    PillButton { kind: "ghost"; compact: true; glyph: "library"; text: qsTr("Browse presets"); onClicked: studio.page = "library" }
                }
                Card {
                    Layout.fillWidth: true
                    padding: Theme.s1
                    ColumnLayout {
                        width: parent.width
                        spacing: 0
                        Repeater {
                            model: studio.scenes.slice(0, 5)
                            delegate: ItemDelegate {
                                id: recent
                                required property var modelData
                                Layout.fillWidth: true
                                implicitHeight: 38
                                leftPadding: Theme.s3
                                rightPadding: Theme.s3
                                onClicked: studio.openScene(modelData.id)
                                background: Rectangle { radius: Theme.radiusControl; color: recent.hovered ? Theme.hover : "transparent" }
                                contentItem: RowLayout {
                                    spacing: Theme.s3
                                    Icon { name: "scene"; size: 14; color: Theme.text3 }
                                    Text { Layout.fillWidth: true; text: recent.modelData.name; color: Theme.text; elide: Text.ElideRight }
                                    Icon { name: "chevronRight"; size: 12; color: Theme.text3 }
                                }
                                Accessible.name: modelData.name
                            }
                        }
                    }
                }
            }

            Item { implicitHeight: Theme.s4 }
        }
    }
}
