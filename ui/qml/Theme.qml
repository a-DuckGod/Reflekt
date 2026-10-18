pragma Singleton
import QtQuick

// Design tokens (docs/design-spec.md). `dark` is bound from Main.qml.
QtObject {
    property bool dark: false
    property bool translucent: false   // true when the window shows the Mica backdrop

    // colour
    readonly property color bg: dark ? "#15161A" : "#F3F4F7"
    readonly property color surface: translucent ? (dark ? Qt.rgba(32/255, 34/255, 40/255, 0.72) : Qt.rgba(1, 1, 1, 0.72)) : (dark ? "#1A1C21" : "#FAFAFC")
    readonly property color surfaceSolid: dark ? "#1E2026" : "#FFFFFF"
    readonly property color surfaceRaised: dark ? "#262830" : "#FFFFFF"
    readonly property color canvas: dark ? "#121317" : "#EEF0F4"
    readonly property color border: dark ? Qt.rgba(1, 1, 1, 0.09) : Qt.rgba(15/255, 20/255, 30/255, 0.11)
    readonly property color borderStrong: dark ? Qt.rgba(1, 1, 1, 0.18) : Qt.rgba(15/255, 20/255, 30/255, 0.22)
    readonly property color text: dark ? "#ECEEF2" : "#14161B"
    readonly property color text2: dark ? "#A3A9B5" : "#5A606C"
    readonly property color text3: dark ? "#757B87" : "#868B96"
    readonly property color accent: dark ? "#7C89FF" : "#4B5BFF"
    readonly property color accentSoft: dark ? Qt.rgba(124/255, 137/255, 1, 0.16) : Qt.rgba(75/255, 91/255, 1, 0.11)
    readonly property color textOnAccent: "#FFFFFF"
    readonly property color video: dark ? "#5AB2FF" : "#2F9BFF"
    readonly property color audio: dark ? "#3FD69A" : "#1FB57A"
    readonly property color data: dark ? "#B994FF" : "#A06BFF"
    readonly property color ok: dark ? "#3CC27D" : "#1E9E5A"
    readonly property color warn: dark ? "#F0A43A" : "#C77700"
    readonly property color err: dark ? "#FF6B6B" : "#D93B3B"
    readonly property color hover: dark ? Qt.rgba(1, 1, 1, 0.06) : Qt.rgba(0, 0, 0, 0.045)

    function mediaColor(m) { return m === "video" ? video : m === "audio" ? audio : data }
    function severityColor(s) { return s === "error" ? err : s === "warning" ? warn : s === "info" ? text2 : ok }

    // spacing (8-pt grid)
    readonly property int s1: 4
    readonly property int s2: 8
    readonly property int s3: 12
    readonly property int s4: 16
    readonly property int s6: 24
    readonly property int s8: 32

    // geometry
    readonly property int radiusControl: 6
    readonly property int radiusCard: 10
    readonly property int radiusPanel: 14
    readonly property int controlHeight: 32

    // type
    readonly property string fontFamily: "Segoe UI Variable Text"
    readonly property string fontDisplay: "Segoe UI Variable Display"
    readonly property string mono: "Cascadia Mono"
    readonly property int caption: 12
    readonly property int body: 14
    readonly property int title: 18
    readonly property int display: 24

    // motion (0 when the OS asks for reduced motion is handled per-animation)
    readonly property int fast: 120
    readonly property int medium: 200
}
