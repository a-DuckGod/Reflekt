import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Reflekt.Ui

// Self-test, for testers: exports short test clips with every encoder and preset this PC has,
// checks each file, and saves the results, system info and logs as one zip to send.
Item {
    id: page
    readonly property var st: studio.selfCheck

    function statusColor(s) { return s === "pass" ? Theme.ok : s === "fail" ? Theme.err : Theme.text3 }
    function statusText(s) { return s === "pass" ? qsTr("Passed") : s === "fail" ? qsTr("Failed") : qsTr("Skipped") }

    ScrollView {
        id: sv
        objectName: "selfTestScroll"
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true
        ColumnLayout {
            x: Theme.s4
            width: Math.min(820, sv.availableWidth - 2 * Theme.s4)
            spacing: Theme.s2

            Item { height: Theme.s3 }
            Text { text: qsTr("Self-test"); color: Theme.text; font.pixelSize: Theme.title; font.family: Theme.fontDisplay; font.weight: Font.DemiBold }
            Text {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: Theme.text2
                text: qsTr("Checks that Reflekt works on this PC: it exports short test clips with each graphics card encoder, the processor encoders and every built-in preset, then plays back and measures each file. When it's done, it saves one zip on your Desktop with the results, this PC's hardware and software versions, and Reflekt's logs, ready to send to the Reflekt team.")
            }
            Text {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: Theme.text3
                font.pixelSize: Theme.caption
                text: qsTr("The full run takes a few minutes and uses the graphics card and processor fully. Nothing is sent anywhere: you decide whether to share the zip. Your user name is taken out of the folder paths in it; the logs may still name files you exported before.")
            }

            RowLayout {
                Layout.topMargin: Theme.s2
                spacing: Theme.s2
                PillButton {
                    kind: "primary"
                    glyph: "checklist"
                    text: page.st.running ? qsTr("Running…") : page.st.state === "idle" ? qsTr("Run self-test") : qsTr("Run again")
                    enabled: !page.st.running
                    onClicked: page.st.run()
                    Accessible.name: qsTr("Run self-test")
                }
                PillButton {
                    visible: page.st.running
                    enabled: page.st.state === "running"
                    text: page.st.state === "stopping" ? qsTr("Stopping…") : qsTr("Stop and save")
                    onClicked: page.st.stop()
                }
                Item { width: Theme.s2 }
                ToggleSwitch {
                    id: quickSwitch
                    enabled: !page.st.running
                    checked: page.st.quick
                    onToggled: page.st.quick = checked
                    Accessible.name: qsTr("Quick run")
                }
                Text { text: qsTr("Quick run (about a minute, fewer checks)"); color: page.st.running ? Theme.text3 : Theme.text }
                Item { Layout.fillWidth: true }
            }

            // ---- progress ----
            ColumnLayout {
                visible: page.st.running
                Layout.fillWidth: true
                Layout.topMargin: Theme.s3
                spacing: Theme.s1
                Rectangle {  // progress: checks done of all checks
                    Layout.fillWidth: true
                    implicitHeight: 6
                    radius: 3
                    color: Theme.border
                    Accessible.role: Accessible.ProgressBar
                    Accessible.name: qsTr("Self-test progress")
                    Rectangle {
                        height: parent.height
                        radius: 3
                        color: Theme.accent
                        width: page.st.total > 0 ? parent.width * Math.min(1, page.st.done / page.st.total) : 0
                        Behavior on width { NumberAnimation { duration: Theme.medium; easing.type: Theme.ease } }
                    }
                }
                Text {
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    color: Theme.text2
                    text: page.st.state === "stopping" ? qsTr("Finishing the current check, then saving the results…")
                        : page.st.total === 0 ? qsTr("Looking at this PC…")
                        : page.st.current !== "" ? qsTr("Check %1 of %2: %3").arg(Math.min(page.st.done + 1, page.st.total)).arg(page.st.total).arg(page.st.current)
                        : qsTr("Check %1 of %2").arg(Math.min(page.st.done + 1, page.st.total)).arg(page.st.total)
                }
            }

            // ---- counts ----
            RowLayout {
                visible: page.st.state !== "idle" && page.st.total > 0
                Layout.topMargin: Theme.s2
                spacing: Theme.s6
                Text { text: qsTr("Passed: %1").arg(page.st.passed); color: Theme.ok; font.weight: Font.DemiBold }
                Text { text: qsTr("Failed: %1").arg(page.st.failed); color: page.st.failed > 0 ? Theme.err : Theme.text3; font.weight: Font.DemiBold }
                Text { text: qsTr("Skipped: %1").arg(page.st.skipped); color: Theme.text3 }
            }

            // ---- where the zip is ----
            Card {
                visible: page.st.state === "done"
                Layout.fillWidth: true
                Layout.topMargin: Theme.s2
                ColumnLayout {
                    width: parent.width
                    spacing: Theme.s2
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        color: Theme.text
                        font.weight: Font.DemiBold
                        text: page.st.stoppedEarly ? qsTr("Stopped early. The results so far are saved.")
                            : page.st.failed > 0 ? qsTr("Done. Some checks failed: the zip has the details the Reflekt team needs.")
                            : qsTr("Done. Everything this PC can run passed.")
                    }
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        color: Theme.text2
                        text: qsTr("Saved as “%1” on your Desktop. Please send this file to the Reflekt team.").arg(page.st.zipName)
                    }
                    RowLayout {
                        PillButton { compact: true; text: qsTr("Show in folder"); onClicked: page.st.showZip() }
                        Item { Layout.fillWidth: true }
                    }
                }
            }
            Text {
                visible: page.st.state === "error"
                Layout.fillWidth: true
                Layout.topMargin: Theme.s2
                wrapMode: Text.Wrap
                color: Theme.err
                text: page.st.error
            }

            // ---- results, failures first ----
            SectionHeader { visible: resultsList.count > 0; text: qsTr("Results") }
            Repeater {
                id: resultsList
                model: {
                    const r = page.st.results.slice()
                    const rank = s => s === "fail" ? 0 : s === "pass" ? 1 : 2
                    return r.sort((a, b) => rank(a.status) - rank(b.status))
                }
                delegate: RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: Theme.s3
                    Text {
                        Layout.preferredWidth: 70
                        Layout.alignment: Qt.AlignTop
                        text: page.statusText(modelData.status)
                        color: page.statusColor(modelData.status)
                        font.weight: Font.DemiBold
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 0
                        Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text; text: modelData.name }
                        Text {
                            visible: !!modelData.detail
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            color: Theme.text3
                            font.pixelSize: Theme.caption
                            text: modelData.detail || ""
                        }
                    }
                    Text {
                        Layout.alignment: Qt.AlignTop
                        visible: modelData.status !== "skipped"
                        color: Theme.text3
                        font.pixelSize: Theme.caption
                        text: qsTr("%1 s").arg(Number(modelData.seconds).toFixed(1))
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                Layout.topMargin: Theme.s4
                wrapMode: Text.Wrap
                color: Theme.text3
                font.pixelSize: Theme.caption
                text: qsTr("Exporting from Premiere Pro, Media Encoder and After Effects isn't part of the self-test: those steps stay in the tester checklist.")
            }
            Item { height: Theme.s6 }
        }
    }
}
