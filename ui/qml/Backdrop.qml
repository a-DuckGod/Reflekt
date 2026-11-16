import QtQuick
import QtQuick.Shapes

// What the glass panels float over when the system backdrop (Mica) isn't behind the
// window: a quiet vertical gradient with three soft glows. Static geometry, drawn once
// and kept by the scene graph; nothing here animates or re-renders.
Rectangle {
    id: back
    gradient: Gradient {
        GradientStop { position: 0; color: Theme.backdropTop }
        GradientStop { position: 1; color: Theme.backdropBottom }
    }

    component Glow: Shape {
        id: glow
        property color tint
        property real size: 900
        readonly property real baseSize: 512
        width: baseSize
        height: baseSize
        scale: size / baseSize
        transformOrigin: Item.TopLeft
        // Baked once at fixed size and scaled on GPU so resize never re-tessellates curves.
        layer.enabled: true
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeWidth: -1
            fillGradient: RadialGradient {
                centerX: glow.baseSize / 2; centerY: glow.baseSize / 2
                focalX: centerX; focalY: centerY
                centerRadius: glow.baseSize / 2
                GradientStop { position: 0; color: glow.tint }
                GradientStop { position: 1; color: Qt.rgba(glow.tint.r, glow.tint.g, glow.tint.b, 0) }
            }
            PathAngleArc { centerX: glow.baseSize / 2; centerY: glow.baseSize / 2; radiusX: glow.baseSize / 2; radiusY: glow.baseSize / 2; startAngle: 0; sweepAngle: 360 }
        }
    }

    clip: true
    Glow { tint: Theme.glowA; size: Math.max(700, back.width * 0.62); x: -size * 0.30; y: -size * 0.38 }
    Glow { tint: Theme.glowB; size: Math.max(700, back.width * 0.58); x: back.width - size * 0.62; y: back.height - size * 0.55 }
    Glow { tint: Theme.glowC; size: Math.max(520, back.width * 0.40); x: back.width * 0.52; y: -size * 0.45 }
}
