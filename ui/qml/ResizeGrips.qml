import QtQuick

// Resize grips along the edges and corners of a window without a Windows frame.
// Put it in the window's content (it fills it) after everything else: it sits on top.
Item {
    id: grips
    required property var window
    anchors.fill: parent
    z: 100
    Repeater {
        model: [
            { e: Qt.LeftEdge, x: 0, y: 6, w: 5, h: -12, c: Qt.SizeHorCursor },
            { e: Qt.RightEdge, x: -5, y: 6, w: 5, h: -12, c: Qt.SizeHorCursor },
            { e: Qt.TopEdge, x: 6, y: 0, w: -12, h: 5, c: Qt.SizeVerCursor },
            { e: Qt.BottomEdge, x: 6, y: -5, w: -12, h: 5, c: Qt.SizeVerCursor },
            { e: Qt.LeftEdge | Qt.TopEdge, x: 0, y: 0, w: 6, h: 6, c: Qt.SizeFDiagCursor },
            { e: Qt.RightEdge | Qt.TopEdge, x: -6, y: 0, w: 6, h: 6, c: Qt.SizeBDiagCursor },
            { e: Qt.LeftEdge | Qt.BottomEdge, x: 0, y: -6, w: 6, h: 6, c: Qt.SizeBDiagCursor },
            { e: Qt.RightEdge | Qt.BottomEdge, x: -6, y: -6, w: 6, h: 6, c: Qt.SizeFDiagCursor }
        ]
        delegate: MouseArea {
            required property var modelData
            enabled: grips.window.visibility !== Window.Maximized
            x: modelData.x < 0 ? grips.width + modelData.x : modelData.x
            y: modelData.y < 0 ? grips.height + modelData.y : modelData.y
            width: modelData.w < 0 ? grips.width + modelData.w - modelData.x : modelData.w
            height: modelData.h < 0 ? grips.height + modelData.h - modelData.y : modelData.h
            cursorShape: modelData.c
            onPressed: grips.window.startSystemResize(modelData.e)
        }
    }
}
