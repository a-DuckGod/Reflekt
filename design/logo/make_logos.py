"""Generates the Reflekt logo as exact geometry: the SVG mark and the Windows icon.

Rounded corners are real arcs (not thick strokes), and overlaps are clip paths, so the
shapes stay clean at every size and in every renderer (browsers and Qt SVG alike). The
icon is rasterised here from the same shapes, each size on its own (16 x 16 samples per
pixel), instead of being scaled down from one big image.

    python design/logo/make_logos.py
        -> design/logo/option-a.svg, option-b.svg   (the two finalists)
        -> studio/assets/logo.svg                    (the chosen mark, option B)
        -> studio/assets/reflekt.ico                 (exe, taskbar and installer icon)
        and Transcode's mark through make_transcode_logos.py
"""
import io
import math
import pathlib
import struct

OUT = pathlib.Path(__file__).parent
ASSETS = OUT.parent.parent / "studio" / "assets"
ICO_SIZES = (16, 20, 24, 32, 40, 48, 64, 96, 128, 256)


def rounded_polygon(pts, r):
    """SVG path for a convex polygon whose corners are circular arcs of radius r
    (one radius, or one per corner; 0 keeps that corner sharp)."""
    n = len(pts)
    radii = r if isinstance(r, (list, tuple)) else [r] * n
    d = []
    for i in range(n):
        p0, p1, p2 = pts[i - 1], pts[i], pts[(i + 1) % n]
        r = radii[i]
        if r == 0:
            d.append(("M" if i == 0 else "L") + f"{p1[0]:.2f} {p1[1]:.2f}")
            continue
        a = (p0[0] - p1[0], p0[1] - p1[1])
        b = (p2[0] - p1[0], p2[1] - p1[1])
        la, lb = math.hypot(*a), math.hypot(*b)
        ang = math.acos((a[0] * b[0] + a[1] * b[1]) / (la * lb))
        t = r / math.tan(ang / 2)  # distance from the corner to where the arc meets each edge
        s = (p1[0] + a[0] / la * t, p1[1] + a[1] / la * t)
        e = (p1[0] + b[0] / lb * t, p1[1] + b[1] / lb * t)
        sweep = 1 if (a[0] * b[1] - a[1] * b[0]) < 0 else 0
        d.append(("M" if i == 0 else "L") + f"{s[0]:.2f} {s[1]:.2f}")
        d.append(f"A{r} {r} 0 0 {sweep} {e[0]:.2f} {e[1]:.2f}")
    return " ".join(d) + "Z"


TILE = '<rect width="256" height="256" rx="60" fill="url(#{id})"/>'


def option_a():
    """The rounded R behind a mirrored play button."""
    left = rounded_polygon([(70, 82), (125, 128), (70, 174)], 12)
    right = rounded_polygon([(186, 82), (131, 128), (186, 174)], 12)
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">
  <defs>
    <linearGradient id="ta" x1="0" y1="0" x2="0.35" y2="1">
      <stop offset="0" stop-color="#6B77FF"/>
      <stop offset="1" stop-color="#3A46E0"/>
    </linearGradient>
  </defs>
  {TILE.format(id="ta")}
  <path d="M86 196V60h50a38 38 0 0 1 0 76H86m46 0l42 60" fill="none" stroke="#fff" stroke-opacity="0.2" stroke-width="28" stroke-linecap="round" stroke-linejoin="round"/>
  <path d="{left}" fill="#fff"/>
  <path d="{right}" fill="#fff" fill-opacity="0.55"/>
</svg>
'''


# Option B, the chosen mark: a prism of two triangles whose overlap mixes their colours.
B_TILE = ("#20233A", "#11121C")  # gradient from the top left towards the bottom (x2 0.35, y2 1)
B_T1 = ([(108, 58), (178, 190), (38, 190)], 14, "#5B67FF")
B_T2 = ([(148, 58), (218, 190), (78, 190)], 14, "#FF8A5B")
B_MIX = "#C25BE8"


def line_cross(p, q, r, s):
    """Where line p-q meets line r-s."""
    d = (q[0] - p[0]) * (s[1] - r[1]) - (q[1] - p[1]) * (s[0] - r[0])
    u = ((r[0] - p[0]) * (s[1] - r[1]) - (r[1] - p[1]) * (s[0] - r[0])) / d
    return (p[0] + u * (q[0] - p[0]), p[1] + u * (q[1] - p[1]))


def b_overlap():
    """The overlap of the two triangles as its own shape (Qt's SVG renderer ignores clip
    paths). T2 is T1 moved right, so the overlap is a triangle: T2's left edge and T1's
    right edge meet in a sharp top corner, and its two bottom corners are T2's bottom-left
    and T1's bottom-right arcs, unchanged."""
    a1, b1, _ = B_T1[0]  # top, bottom right, bottom left
    a2, _, c2 = B_T2[0]
    top = line_cross(c2, a2, a1, b1)
    return [top, b1, c2], [0, B_T1[1], B_T2[1]]


def option_b():
    """A prism of two triangles; where they overlap the colours mix, like the two circles."""
    t1 = rounded_polygon(*B_T1[:2])
    t2 = rounded_polygon(*B_T2[:2])
    mix = rounded_polygon(*b_overlap())
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">
  <defs>
    <linearGradient id="tb" x1="0" y1="0" x2="0.35" y2="1">
      <stop offset="0" stop-color="{B_TILE[0]}"/>
      <stop offset="1" stop-color="{B_TILE[1]}"/>
    </linearGradient>
  </defs>
  {TILE.format(id="tb")}
  <path d="{t1}" fill="{B_T1[2]}"/>
  <path d="{t2}" fill="{B_T2[2]}"/>
  <path d="{mix}" fill="{B_MIX}"/>
</svg>
'''


# ---------- raster (the .ico) ----------

def rounded_polygon_points(pts, r, steps=96):
    """The outline of rounded_polygon() as points: each corner arc sampled finely."""
    n = len(pts)
    out = []
    for i in range(n):
        p0, p1, p2 = pts[i - 1], pts[i], pts[(i + 1) % n]
        a = (p0[0] - p1[0], p0[1] - p1[1])
        b = (p2[0] - p1[0], p2[1] - p1[1])
        la, lb = math.hypot(*a), math.hypot(*b)
        ua, ub = (a[0] / la, a[1] / la), (b[0] / lb, b[1] / lb)
        ang = math.acos(ua[0] * ub[0] + ua[1] * ub[1])
        bis = (ua[0] + ub[0], ua[1] + ub[1])
        lbis = math.hypot(*bis)
        d = r / math.sin(ang / 2)  # corner to arc centre, along the bisector
        c = (p1[0] + bis[0] / lbis * d, p1[1] + bis[1] / lbis * d)
        t = r / math.tan(ang / 2)
        s = (p1[0] + ua[0] * t, p1[1] + ua[1] * t)
        e = (p1[0] + ub[0] * t, p1[1] + ub[1] * t)
        a0 = math.atan2(s[1] - c[1], s[0] - c[0])
        a1 = math.atan2(e[1] - c[1], e[0] - c[0])
        da = (a1 - a0 + math.pi) % (2 * math.pi) - math.pi  # the short way round: arcs span < 180 degrees
        for k in range(steps + 1):
            th = a0 + da * k / steps
            out.append((c[0] + r * math.cos(th), c[1] + r * math.sin(th)))
    return out


def coverage(points, size, ss):
    """Fraction of each pixel the polygon covers, from ss x ss samples per pixel."""
    import numpy as np
    from PIL import Image, ImageDraw
    big = size * ss
    k = big / 256
    img = Image.new("L", (big, big), 0)
    ImageDraw.Draw(img).polygon([(x * k, y * k) for x, y in points], fill=255)
    a = np.asarray(img, dtype=np.float32) / 255
    return a.reshape(size, ss, size, ss).mean(axis=(1, 3)), a


def hex_rgb(h):
    import numpy as np
    return np.array([int(h[i:i + 2], 16) / 255 for i in (1, 3, 5)], dtype=np.float32)


def render_b(size):
    """Option B as an RGBA image of size x size: the same shapes as the SVG."""
    import numpy as np
    from PIL import Image
    ss = 16
    tile, _ = coverage(rounded_polygon_points([(0, 0), (256, 0), (256, 256), (0, 256)], 60), size, ss)
    t1, t1_big = coverage(rounded_polygon_points(*B_T1[:2]), size, ss)
    t2, t2_big = coverage(rounded_polygon_points(*B_T2[:2]), size, ss)
    mix = np.minimum(t1_big, t2_big).reshape(size, ss, size, ss).mean(axis=(1, 3))  # T2 clipped by T1

    # SVG objectBoundingBox gradient from (0, 0) to (0.35, 1) of the tile
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32)
    px, py = (xx + 0.5) * 256 / size, (yy + 0.5) * 256 / size
    vx, vy = 0.35 * 256, 256.0
    g = np.clip((px * vx + py * vy) / (vx * vx + vy * vy), 0, 1)[..., None]
    c0, c1 = hex_rgb(B_TILE[0]), hex_rgb(B_TILE[1])

    # premultiplied "source over", layer by layer
    rgb = (c0 + (c1 - c0) * g) * tile[..., None]
    alpha = tile.copy()
    for cov, colour in ((t1, B_T1[2]), (t2, B_T2[2]), (mix, B_MIX)):
        a = cov[..., None]
        rgb = hex_rgb(colour) * a + rgb * (1 - a)
        alpha = cov + alpha * (1 - cov)
    out = np.zeros((size, size, 4), dtype=np.float32)
    nz = alpha > 0
    out[..., :3][nz] = rgb[nz] / alpha[nz][..., None]
    out[..., 3] = alpha
    return Image.fromarray(np.round(np.clip(out, 0, 1) * 255).astype(np.uint8), "RGBA")


def write_ico(path, images):
    """An .ico of PNG-compressed entries, one per size (Windows Vista and later read these)."""
    blobs = []
    for im in images:
        buf = io.BytesIO()
        im.save(buf, "PNG", optimize=True)
        blobs.append(buf.getvalue())
    head = struct.pack("<HHH", 0, 1, len(images))
    offset = len(head) + 16 * len(images)
    entries = b""
    for im, blob in zip(images, blobs):
        w = im.width if im.width < 256 else 0  # 0 means 256
        entries += struct.pack("<BBBBHHII", w, w, 0, 0, 1, 32, len(blob), offset)
        offset += len(blob)
    path.write_bytes(head + entries + b"".join(blobs))


if __name__ == "__main__":
    for name, svg in (("option-a.svg", option_a()), ("option-b.svg", option_b())):
        (OUT / name).write_text(svg, encoding="utf-8")
        print(OUT / name)
    (ASSETS / "logo.svg").write_text(option_b(), encoding="utf-8")
    print(ASSETS / "logo.svg")
    write_ico(ASSETS / "reflekt.ico", [render_b(s) for s in ICO_SIZES])
    print(ASSETS / "reflekt.ico")
    import runpy  # Transcode's mark, with its own options page
    runpy.run_path(str(OUT / "make_transcode_logos.py"), run_name="__main__")
