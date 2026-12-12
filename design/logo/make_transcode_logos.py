"""Logo options for Reflekt Transcode, in the family of Studio's prism (make_logos.py):
the same dark tile, the same blue / orange / violet, real arcs for every rounded corner.

    python design/logo/make_transcode_logos.py
        -> design/logo/transcode-option-a.svg ... -d.svg
        -> design/logo/transcode-options.html   (side by side, large and at icon sizes)
        -> transcode/assets/logo.svg, transcode.ico   (the chosen mark, "Through": T2 on transcode-concepts.html)

make_logos.py runs this too, so one command regenerates both apps' marks.
"""
import math
import pathlib

from make_logos import (B_MIX, B_T1, B_T2, B_TILE, ICO_SIZES, TILE, coverage, hex_rgb, line_cross,
                        rounded_polygon, rounded_polygon_points, write_ico)

OUT = pathlib.Path(__file__).parent
ASSETS = OUT.parent.parent / "transcode" / "assets"
BLUE, ORANGE, VIOLET = B_T1[2], B_T2[2], B_MIX


def svg(body):
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">
  <defs>
    <linearGradient id="tt" x1="0" y1="0" x2="0.35" y2="1">
      <stop offset="0" stop-color="{B_TILE[0]}"/>
      <stop offset="1" stop-color="{B_TILE[1]}"/>
    </linearGradient>
  </defs>
  {TILE.format(id="tt")}
{body}</svg>
'''


def option_a():
    """Relay: Studio's two triangles turned into a fast-forward. Blue goes in, orange comes
    out, and where they overlap the colours mix, as in Studio's mark."""
    t1 = [(58, 66), (152, 128), (58, 190)]
    t2 = [(104, 66), (198, 128), (104, 190)]
    top = line_cross(t2[0], t2[2], t1[0], t1[1])
    bot = line_cross(t2[0], t2[2], t1[2], t1[1])
    return svg(f'''  <path d="{rounded_polygon(t1, 14)}" fill="{BLUE}"/>
  <path d="{rounded_polygon(t2, 14)}" fill="{ORANGE}"/>
  <path d="{rounded_polygon([top, t1[1], bot], [0, 14, 0])}" fill="{VIOLET}"/>
''')


def option_b():
    """Cycle: two arrows chasing round a circle, blue to orange: one file becomes another."""
    r, cx, cy, w = 62, 128, 128, 26

    def arc(a0, a1):
        p = lambda a: (cx + r * math.cos(math.radians(a)), cy + r * math.sin(math.radians(a)))
        (x0, y0), (x1, y1) = p(a0), p(a1)
        return f"M{x0:.2f} {y0:.2f} A{r} {r} 0 0 1 {x1:.2f} {y1:.2f}"

    def head(a, colour):  # arrowhead at angle a, pointing along the clockwise direction
        t = math.radians(a)
        px, py = cx + r * math.cos(t), cy + r * math.sin(t)
        dx, dy = -math.sin(t), math.cos(t)  # clockwise tangent
        nx, ny = math.cos(t), math.sin(t)
        tip = (px + dx * 40, py + dy * 40)
        b1 = (px + nx * 34 - dx * 4, py + ny * 34 - dy * 4)
        b2 = (px - nx * 34 - dx * 4, py - ny * 34 - dy * 4)
        return f'  <path d="{rounded_polygon([tip, b2, b1], 8)}" fill="{colour}"/>\n'

    return svg(f'''  <path d="{arc(196, 312)}" fill="none" stroke="{BLUE}" stroke-width="{w}" stroke-linecap="round"/>
{head(312, BLUE)}  <path d="{arc(16, 132)}" fill="none" stroke="{ORANGE}" stroke-width="{w}" stroke-linecap="round"/>
{head(132, ORANGE)}''')


def option_c():
    """Batch: a queue of clips, each with its play button: the back ones still blue, the front
    one done in orange."""
    w, h, dx, dy = 124, 84, 22, 36

    def card(x, y, colour, opacity):
        d = rounded_polygon([(x, y), (x + w, y), (x + w, y + h), (x, y + h)], 18)
        # the play button sits top left, in the strip the next card leaves visible
        t = rounded_polygon([(x + 15, y + 9), (x + 33, y + 18.5), (x + 15, y + 28)], 3.5)
        return (f'  <path d="{d}" fill="{colour}" fill-opacity="{opacity}"/>\n'
                f'  <path d="{t}" fill="{B_TILE[1]}" fill-opacity="0.85"/>\n')

    x0, y0 = 128 - (w + 2 * dx) / 2, 128 - (h + 2 * dy) / 2
    return svg(card(x0, y0, BLUE, 1) + card(x0 + dx, y0 + dy, VIOLET, 1) + card(x0 + 2 * dx, y0 + 2 * dy, ORANGE, 1))


def option_d():
    """Prism: light through a see-through prism, blue in and orange out; where the beams pass
    behind the glass their colours mix with it, as in Studio's mark."""
    prism = [(128, 58), (198, 190), (58, 190)]
    beam_in = rounded_polygon([(30, 132), (132, 132), (132, 160), (30, 160)], [14, 0, 0, 14])
    beam_out = rounded_polygon([(124, 132), (226, 132), (226, 160), (124, 160)], [0, 14, 14, 0])
    return svg(f'''  <path d="{beam_in}" fill="{BLUE}"/>
  <path d="{beam_out}" fill="{ORANGE}"/>
  <path d="{rounded_polygon(prism, 14)}" fill="{VIOLET}" fill-opacity="0.72"/>
''')


def queue_layers():
    """Option E's shapes, bottom to top: (corner points, radius, colour, opacity)."""
    layers = []
    # the top row sits 16 px further right (the next file in line); the group stays centred
    for i, (colour, shift) in enumerate(((BLUE, 8), (VIOLET, -8), (ORANGE, -8))):
        y, x = 62 + i * 48, 56 + shift
        layers.append(([(x, y), (x + 144, y), (x + 144, y + 36), (x, y + 36)], 18, colour, 1.0))
        layers.append(([(x + 16, y + 8), (x + 38, y + 18), (x + 16, y + 28)], 4, B_TILE[1], 0.85))
    return layers


def option_e():
    """Queue: three files in a row, each with its play button; the last one is done."""
    return svg("".join(f'  <path d="{rounded_polygon(pts, r)}" fill="{c}"' + (f' fill-opacity="{o}"' if o < 1 else "") + "/>\n"
                       for pts, r, c, o in queue_layers()))


def render_layers(layers, size):
    """Layers (as queue_layers() gives them) on the tile, as an RGBA image of size x size."""
    import numpy as np
    from PIL import Image
    ss = 16
    tile, _ = coverage(rounded_polygon_points([(0, 0), (256, 0), (256, 256), (0, 256)], 60), size, ss)
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32)
    px, py = (xx + 0.5) * 256 / size, (yy + 0.5) * 256 / size
    vx, vy = 0.35 * 256, 256.0  # the tile gradient runs from (0, 0) to (0.35, 1)
    g = np.clip((px * vx + py * vy) / (vx * vx + vy * vy), 0, 1)[..., None]
    c0, c1 = hex_rgb(B_TILE[0]), hex_rgb(B_TILE[1])
    rgb = (c0 + (c1 - c0) * g) * tile[..., None]  # premultiplied
    alpha = tile.copy()
    for pts, r, colour, opacity in layers:
        cov, _ = coverage(rounded_polygon_points(pts, r), size, ss)
        a = (cov * opacity)[..., None]
        rgb = hex_rgb(colour) * a + rgb * (1 - a)
        alpha = a[..., 0] + alpha * (1 - a[..., 0])
    out = np.zeros((size, size, 4), dtype=np.float32)
    nz = alpha > 0
    out[..., :3][nz] = rgb[nz] / alpha[nz][..., None]
    out[..., 3] = alpha
    return Image.fromarray(np.round(np.clip(out, 0, 1) * 255).astype(np.uint8), "RGBA")


def fan_layers():
    """Option M's shapes: three clips fanned to the right, each with its play button in the
    middle. The cards are narrow and far apart enough that every button shows."""
    w, h, dx, dy, size = 86, 72, 59, 20, 26
    x0, y0 = 128 - (w + 2 * dx) / 2, 128 - (h + 2 * dy) / 2
    layers = []
    for i, colour in enumerate((BLUE, VIOLET, ORANGE)):
        x, y = x0 + i * dx, y0 + i * dy
        layers.append(([(x, y), (x + w, y), (x + w, y + h), (x, y + h)], 16, colour, 1.0))
        tw = size * 0.88  # centre the button by its own centroid, which sits a third of the way in
        cx, cy = x + w / 2 - tw / 3, y + h / 2
        layers.append(([(cx, cy - size / 2), (cx + tw, cy), (cx, cy + size / 2)], 4, B_TILE[1], 0.85))
    return layers


def option_m():
    """Fan: three clips fanned out to the right, each with its play button in the middle."""
    return svg("".join(f'  <path d="{rounded_polygon(pts, r)}" fill="{c}"' + (f' fill-opacity="{o}"' if o < 1 else "") + "/>\n"
                       for pts, r, c, o in fan_layers()))


def option_f():
    """Morph: a blue circle turning into an orange rounded square; the overlap mixes."""
    return svg(f'''  <defs><clipPath id="sq"><rect x="112" y="76" width="104" height="104" rx="26"/></clipPath></defs>
  <circle cx="98" cy="128" r="54" fill="{BLUE}"/>
  <rect x="112" y="76" width="104" height="104" rx="26" fill="{ORANGE}"/>
  <circle cx="98" cy="128" r="54" fill="{VIOLET}" clip-path="url(#sq)"/>
''')


def option_g():
    """Split: one play button cut in two and shifted, blue half in, orange half out."""
    # one play button (base x 78, tip x 200, y 68..188) cut at x 134; the right part moves 12 px
    bx, tx, top, bot, cut, gap = 78, 200, 68, 188, 134, 12
    k = (cut - bx) / (tx - bx)  # how far along the edges the cut falls
    cy, half = (top + bot) / 2, (bot - top) / 2 * (1 - k)
    left = rounded_polygon([(bx, top), (cut, cy - half), (cut, cy + half), (bx, bot)], [16, 0, 0, 16])
    right = rounded_polygon([(cut + gap, cy - half), (tx + gap, cy), (cut + gap, cy + half)], [0, 12, 0])
    return svg(f'''  <path d="{left}" fill="{BLUE}"/>
  <path d="{right}" fill="{ORANGE}"/>
''')


# ---------- a different look: own colours and shape language, not Studio's prism ----------

def tile(grad, shape="square", extra_defs=""):
    """A tile with its own two-stop gradient; shape "square" (rx 60) or "circle"."""
    a, b = grad
    body = ('<rect width="256" height="256" rx="60" fill="url(#g)"/>' if shape == "square"
            else '<circle cx="128" cy="128" r="128" fill="url(#g)"/>')
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">
  <defs>
    <linearGradient id="g" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0" stop-color="{a}"/>
      <stop offset="1" stop-color="{b}"/>
    </linearGradient>{extra_defs}
  </defs>
  {body}
'''


def option_h():
    """Ember: a warm red-to-amber tile, a bold white play button with speed lines: fast."""
    play = rounded_polygon([(104, 70), (196, 128), (104, 186)], 16)
    lines = "".join(f'  <path d="M{x0} {y}H{x1}" stroke="#fff" stroke-opacity="{o}" stroke-width="14" stroke-linecap="round"/>\n'
                    for x0, x1, y, o in ((46, 86, 100, 0.55), (34, 86, 128, 0.85), (46, 86, 156, 0.55)))
    return tile(("#FF5A4E", "#FFB03A")) + lines + f'  <path d="{play}" fill="#fff"/>\n</svg>\n'


def option_i():
    """Signal: deep blue to cyan, a smooth wave turning into a square wave: one format in, another out."""
    wave = "M40 128 C58 78 76 78 94 128 S130 178 148 128"
    square = "M148 128 V92 H178 V164 H208 V128"
    return (tile(("#0B2A6F", "#12B5CB")) +
            f'''  <path d="{wave}" fill="none" stroke="#fff" stroke-width="16" stroke-linecap="round" stroke-linejoin="round" stroke-opacity="0.7"/>
  <path d="{square}" fill="none" stroke="#fff" stroke-width="16" stroke-linecap="round" stroke-linejoin="round"/>
</svg>
''')


def option_j():
    """Bolt: near-black tile, a white outlined frame and a lime lightning bolt: fast encoding."""
    frame = rounded_polygon([(52, 72), (204, 72), (204, 184), (52, 184)], 22)
    bolt = rounded_polygon([(138, 50), (92, 136), (126, 136), (112, 206), (166, 112), (130, 112)], 4)
    return (tile(("#1A1A1A", "#050505")) +
            f'''  <path d="{frame}" fill="none" stroke="#fff" stroke-width="12"/>
  <path d="{bolt}" fill="#C6FF3D" stroke="#0B0B0B" stroke-width="10" stroke-linejoin="round" paint-order="stroke"/>
</svg>
''')


def option_k():
    """Loop: a round mint-to-teal badge with a white ring of two arrows around a play button."""
    r, w = 70, 15
    import math as m
    def pt(a): return 128 + r * m.cos(m.radians(a)), 128 + r * m.sin(m.radians(a))
    def head(a):
        t = m.radians(a); px, py = pt(a); dx, dy = -m.sin(t), m.cos(t); nx, ny = m.cos(t), m.sin(t)
        return rounded_polygon([(px + dx * 26, py + dy * 26), (px - nx * 20, py - ny * 20), (px + nx * 20, py + ny * 20)], 4)
    arcs = ""
    for a0, a1 in ((205, 320), (25, 140)):
        (x0, y0), (x1, y1) = pt(a0), pt(a1)
        arcs += f'  <path d="M{x0:.1f} {y0:.1f} A{r} {r} 0 0 1 {x1:.1f} {y1:.1f}" fill="none" stroke="#fff" stroke-width="{w}" stroke-linecap="round"/>\n'
        arcs += f'  <path d="{head(a1)}" fill="#fff"/>\n'
    play = rounded_polygon([(114, 104), (152, 128), (114, 152)], 7)
    return tile(("#3EE6B0", "#0E8C8C"), "circle") + arcs + f'  <path d="{play}" fill="#fff"/>\n</svg>\n'


def option_l():
    """Paper: a light tile and a dark ink film frame whose right half is already re-cut in coral."""
    holes = "".join(f'  <rect x="{x}" y="{y}" width="14" height="12" rx="3" fill="#F4F1EA"/>\n'
                    for x in (66, 94, 122, 150, 178) for y in (80, 164))
    return (tile(("#F7F4EE", "#E9E3D8")) +
            f'''  <rect x="52" y="70" width="152" height="116" rx="18" fill="#1F2430"/>
  <path d="M128 70H186A18 18 0 0 1 204 88V168A18 18 0 0 1 186 186H128Z" fill="#FF6B5A"/>
{holes}  <rect x="64" y="100" width="128" height="56" rx="8" fill="#1F2430" fill-opacity="0.0"/>
</svg>
''')


def option_through():
    """Through: three files, each a bar that turns from blue to orange as it passes through.
    The chosen mark (T2 on transcode-concepts.html)."""
    stops = "".join(f'<stop offset="{o}" stop-color="{c}"/>' for o, c in THROUGH_STOPS)
    bars = "".join(f'  <path d="{rounded_polygon(pts, r)}" fill="url(#through)"/>\n' for pts, r in through_rows())
    return svg(f'''  <defs><linearGradient id="through" x1="0" y1="0" x2="1" y2="0">{stops}</linearGradient></defs>
{bars}''')


THROUGH_STOPS = ((0.15, BLUE), (0.5, VIOLET), (0.85, ORANGE))  # along each bar, left to right


def through_rows():
    """The three bars: (corner points, radius)."""
    return [([(48, y), (208, y), (208, y + 30), (48, y + 30)], 15) for y in (73, 113, 153)]


def render_through(size):
    """option_through() as an RGBA image of size x size: the tile, then each bar filled with
    the gradient across its own width (the SVG's objectBoundingBox gradient)."""
    import numpy as np
    from PIL import Image
    ss = 16
    tile, _ = coverage(rounded_polygon_points([(0, 0), (256, 0), (256, 256), (0, 256)], 60), size, ss)
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32)
    px, py = (xx + 0.5) * 256 / size, (yy + 0.5) * 256 / size
    vx, vy = 0.35 * 256, 256.0
    g = np.clip((px * vx + py * vy) / (vx * vx + vy * vy), 0, 1)[..., None]
    c0, c1 = hex_rgb(B_TILE[0]), hex_rgb(B_TILE[1])
    rgb = (c0 + (c1 - c0) * g) * tile[..., None]
    alpha = tile.copy()
    # the bar gradient: piecewise linear between the stops, flat outside them
    t = np.clip((px - 48) / 160, 0, 1)
    offs = [o for o, _ in THROUGH_STOPS]
    cols = np.stack([hex_rgb(c) for _, c in THROUGH_STOPS])
    grad = np.stack([np.interp(t, offs, cols[:, k]) for k in range(3)], axis=-1).astype(np.float32)
    for pts, r in through_rows():
        cov, _ = coverage(rounded_polygon_points(pts, r), size, ss)
        a = cov[..., None]
        rgb = grad * a + rgb * (1 - a)
        alpha = cov + alpha * (1 - cov)
    out = np.zeros((size, size, 4), dtype=np.float32)
    nz = alpha > 0
    out[..., :3][nz] = rgb[nz] / alpha[nz][..., None]
    out[..., 3] = alpha
    return Image.fromarray(np.round(np.clip(out, 0, 1) * 255).astype(np.uint8), "RGBA")


OPTIONS = {"a": ("Relay", option_a), "b": ("Cycle", option_b), "c": ("Batch", option_c), "d": ("Prism", option_d),
           "e": ("Queue", option_e), "f": ("Morph", option_f), "g": ("Split", option_g),
           "h": ("Ember", option_h), "i": ("Signal", option_i), "j": ("Bolt", option_j), "k": ("Loop", option_k), "l": ("Paper", option_l),
           "m": ("Fan", option_m)}


def preview(svgs):
    studio = (OUT.parent.parent / "studio" / "assets" / "logo.svg").read_text(encoding="utf-8")
    cells = []
    for key, (name, _) in OPTIONS.items():
        s = svgs[key]
        cells.append(f'''<div class="opt"><div class="big">{s}</div>
<div class="small"><span class="d">{s}</span><span class="d s32">{s}</span><span class="d s16">{s}</span>
<span class="l">{s}</span><span class="l s32">{s}</span><span class="l s16">{s}</span></div>
<h2>{key.upper()} · {name}</h2><p>{OPTIONS[key][1].__doc__}</p></div>''')
    return f'''<!DOCTYPE html><html><head><meta charset="utf-8"><title>Reflekt Transcode logo options</title>
<style>body{{font:14px Segoe UI,sans-serif;background:#f3f4f8;color:#1b1c26;margin:32px}}
.row{{display:flex;flex-wrap:wrap;gap:24px}}.opt{{background:#fff;border-radius:16px;padding:20px;width:280px}}
.big svg{{width:200px;height:200px;display:block;margin:0 auto 12px}}
.small{{display:flex;align-items:center;gap:10px;flex-wrap:wrap}}
.small span{{display:inline-flex;padding:6px;border-radius:8px}}.d{{background:#1b1c26}}.l{{background:#e9eaf0}}
.small svg{{width:48px;height:48px}}.s32 svg{{width:32px;height:32px}}.s16 svg{{width:16px;height:16px}}
h2{{font-size:16px;margin:14px 0 4px}}p{{margin:0;color:#555;line-height:1.4}}
.studio{{display:flex;align-items:center;gap:12px;margin-bottom:24px}}.studio svg{{width:56px;height:56px}}</style></head>
<body><h1>Reflekt Transcode: logo options</h1><div class="studio">{studio}<span>Studio's mark, for comparison</span></div>
<div class="row">{"".join(cells)}</div></body></html>'''


if __name__ == "__main__":
    svgs = {}
    for key, (name, make) in OPTIONS.items():
        # each option gets its own gradient id: inline SVGs on one page share one id space
        svgs[key] = make().replace('id="tt"', f'id="tile-{key}"').replace("url(#tt)", f"url(#tile-{key})") \
                          .replace('id="g"', f'id="tile-{key}"').replace("url(#g)", f"url(#tile-{key})")
        (OUT / f"transcode-option-{key}.svg").write_text(svgs[key], encoding="utf-8")
    (OUT / "transcode-options.html").write_text(preview(svgs), encoding="utf-8")
    print(OUT / "transcode-options.html")
    ASSETS.mkdir(exist_ok=True)
    (ASSETS / "logo.svg").write_text(option_through(), encoding="utf-8")
    write_ico(ASSETS / "transcode.ico", [render_through(s) for s in ICO_SIZES])
    print(ASSETS / "logo.svg")
    print(ASSETS / "transcode.ico")
