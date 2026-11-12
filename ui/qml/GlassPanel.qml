import QtQuick

// A panel of the window's chrome. In glass mode (Theme.translucent) it is a rounded,
// translucent layer floating over the window's backdrop, with a hairline border and a
// light top edge; otherwise the flat panel it always was.
// No blur and no shader effect: the depth comes from the backdrop showing through, so a
// panel costs two rectangles to draw, never re-renders on its own, and looks the same
// under software rendering. Panels never overlap each other, so the translucency of one
// is never stacked on another.
Rectangle {
    id: panel
    radius: Theme.translucent ? Theme.radiusPanel : 0
    color: Theme.surface
    border.width: Theme.translucent ? 1 : 0
    border.color: Theme.border

    Rectangle {  // light catching the top edge
        visible: Theme.translucent
        x: panel.radius
        y: 1
        width: panel.width - 2 * panel.radius
        height: 1
        color: Theme.glassEdge
    }
}
