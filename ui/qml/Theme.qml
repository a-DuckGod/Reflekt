pragma Singleton
import QtQuick

// Design tokens (docs/design-spec.md). `dark` is bound from Main.qml.
QtObject {
    property bool dark: false
    // Glass mode (Reflekt Studio): panels are translucent layers over the window's backdrop.
    // Rules that keep text at WCAG AA (4.5:1) there, checked with tests/ui/contrast.py:
    //   - text and text2 may sit on any panel or card; text3 only on a panel or card, never
    //     on a selected row or on the bare backdrop;
    //   - text in the accent colour uses accentText, not accent (accent is for fills);
    //   - nothing but primary text goes on the bare backdrop.
    property bool translucent: false

    // colour
    readonly property color bg: dark ? "#15161A" : "#F3F4F7"
    readonly property color surface: translucent ? (dark ? Qt.rgba(32/255, 34/255, 40/255, 0.72) : Qt.rgba(1, 1, 1, 0.72)) : (dark ? "#1A1C21" : "#FAFAFC")
    readonly property color surfaceSolid: dark ? "#1E2026" : "#FFFFFF"
    readonly property color surfaceRaised: dark ? "#262830" : "#FFFFFF"
    readonly property color canvas: dark ? "#121317" : "#EEF0F4"
    readonly property color border: dark ? Qt.rgba(1, 1, 1, 0.09) : Qt.rgba(15/255, 20/255, 30/255, 0.11)
    readonly property color borderStrong: dark ? Qt.rgba(1, 1, 1, 0.18) : Qt.rgba(15/255, 20/255, 30/255, 0.22)
    readonly property color text: dark ? "#ECEEF2" : "#14161B"
    readonly property color text2: dark ? "#A9AFBB" : "#535966"
    readonly property color text3: dark ? "#8E94A1" : "#666C78"   // was #757B87 / #868B96: 4.3 and 3.5 to 1
    readonly property color accent: dark ? "#7C89FF" : "#4B5BFF"
    readonly property color accentSoft: dark ? Qt.rgba(124/255, 137/255, 1, 0.16) : Qt.rgba(75/255, 91/255, 1, 0.11)
    readonly property color accentText: dark ? "#A5AEFF" : "#3C4BE0"  // accent as a text colour (5:1 on a selected row)
    readonly property color textOnAccent: "#FFFFFF"
    // accent as a fill under textOnAccent (primary buttons, the picked segment, selected text):
    // the dark theme's accent is too pale for white text (3:1), so it gets a deeper blue (5.3:1).
    readonly property color accentFill: dark ? "#4E5BE6" : "#4B5BFF"
    readonly property color video: dark ? "#5AB2FF" : "#2F9BFF"
    readonly property color audio: dark ? "#3FD69A" : "#1FB57A"
    readonly property color data: dark ? "#B994FF" : "#A06BFF"
    readonly property color ok: dark ? "#3CC27D" : "#127A43"     // light values darkened: they are text colours too
    readonly property color warn: dark ? "#F0A43A" : "#9A5B00"
    readonly property color err: dark ? "#FF7A7A" : "#C22F2F"
    readonly property color hover: dark ? Qt.rgba(1, 1, 1, 0.06) : Qt.rgba(0, 0, 0, 0.045)
    // Hover over a solid card, as one opaque colour: animating a solid colour to the translucent
    // `hover` passes through a dark half-transparent grey (the flash on Home's tiles).
    readonly property color hoverSolid: Qt.tint(surfaceSolid, hover)
    readonly property color accentSoftSolid: Qt.tint(surfaceSolid, accentSoft)
    readonly property color pressedSolid: Qt.tint(surfaceSolid, dark ? Qt.rgba(1, 1, 1, 0.10) : Qt.rgba(0, 0, 0, 0.08))

    // glass: the backdrop behind the panels, the light edge on top of a panel, and the
    // soft dark ring that lifts opaque floating pieces (toast, minimap, popups)
    readonly property color backdropTop: dark ? "#0E0F13" : "#E6EAF6"
    readonly property color backdropBottom: dark ? "#16151D" : "#F3EFF8"
    readonly property color glowA: dark ? Qt.rgba(124/255, 137/255, 1, 0.22) : Qt.rgba(75/255, 91/255, 1, 0.20)
    readonly property color glowB: dark ? Qt.rgba(90/255, 178/255, 1, 0.14) : Qt.rgba(47/255, 155/255, 1, 0.16)
    readonly property color glowC: dark ? Qt.rgba(1, 122/255, 200/255, 0.08) : Qt.rgba(1, 122/255, 200/255, 0.12)
    readonly property color glassEdge: dark ? Qt.rgba(1, 1, 1, 0.10) : Qt.rgba(1, 1, 1, 0.85)
    readonly property color shadow: dark ? Qt.rgba(0, 0, 0, 0.30) : Qt.rgba(30/255, 40/255, 80/255, 0.10)

    function mediaColor(m) { return m === "video" ? video : m === "audio" ? audio : data }
    // "1 warning" / "3 warnings", "1 error" / "2 errors" (no "(s)" in English).
    function countText(kind, n) {
        if (kind === "error") return n === 1 ? qsTr("1 error") : qsTr("%1 errors").arg(n)
        return n === 1 ? qsTr("1 warning") : qsTr("%1 warnings").arg(n)
    }
    function severityLabel(s) { return s === "error" ? qsTr("Error") : s === "warning" ? qsTr("Warning") : qsTr("Note") }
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
    readonly property int gap: 8          // between floating panels, and from the window edge
    readonly property int controlHeight: 32

    // type
    // Windows 11's variable UI font. Qt lists it as one family, "Segoe UI Variable": the
    // "... Text" and "... Display" names are not families to it, and asking for them fell
    // back to a face without a semibold, so DemiBold came out as a smeared, squashed fake
    // bold. Windows 10 has no Segoe UI Variable: plain Segoe UI there.
    readonly property bool hasVariableUi: Qt.fontFamilies().indexOf("Segoe UI Variable") >= 0
    readonly property string fontFamily: hasVariableUi ? "Segoe UI Variable" : "Segoe UI"
    readonly property string fontDisplay: fontFamily
    readonly property string mono: "Cascadia Mono"
    // Windows' own icon font (the caption buttons and Settings use it): crisp at every scale.
    // Segoe Fluent Icons on Windows 11, Segoe MDL2 Assets (same code points) on Windows 10.
    readonly property string iconFont: Qt.fontFamilies().indexOf("Segoe Fluent Icons") >= 0 ? "Segoe Fluent Icons" : "Segoe MDL2 Assets"
    readonly property var glyph: ({
        menu: "", add: "", search: "", settings: "", library: "",
        play: "", compare: "", scene: "", save: "", undo: "", redo: "",
        close: "", minimize: "", maximize: "", restore: "", importFile: "",
        quick: "", graph: "", theme: "", chevronRight: "", collapse: "", expand: "",
        enter: "",
        assistant: "", home: "", chevronDown: "", send: "", info: "",
        checklist: "\uE9D5", check: "", ok: "", warning: "", error: "", edit: "", save2: "", update: ""
    })
    readonly property int caption: 12
    readonly property int body: 14
    readonly property int title: 18
    readonly property int display: 24

    // motion (0 when the OS asks for reduced motion is handled per-animation)
    readonly property int fast: 120
    readonly property int medium: 200
    readonly property int ease: Easing.OutCubic
}
