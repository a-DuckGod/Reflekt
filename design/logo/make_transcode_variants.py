"""Variants of the two Transcode finalists, Queue and Batch, on one page.

    python design/logo/make_transcode_variants.py  -> design/logo/transcode-variants.html
"""
import pathlib

from make_logos import B_TILE, rounded_polygon
from make_transcode_logos import BLUE, ORANGE, VIOLET, svg

OUT = pathlib.Path(__file__).parent
DARK = B_TILE[1]


def path(pts, r, colour, opacity=1.0):
    o = f' fill-opacity="{opacity}"' if opacity < 1 else ""
    return f'  <path d="{rounded_polygon(pts, r)}" fill="{colour}"{o}/>\n'


def play(x, y, size, r=4):
    """A play button whose box starts at (x, y), size tall."""
    return [(x, y), (x + size * 0.88, y + size / 2), (x, y + size)], r


def queue(shifts, widths=(144, 144, 144)):
    """Three rows; shifts move each row right (the group is re-centred), widths set their lengths."""
    lefts = [56 + s for s in shifts]
    rights = [l + w for l, w in zip(lefts, widths)]
    dx = 128 - (min(lefts) + max(rights)) / 2
    body = ""
    for i, colour in enumerate((BLUE, VIOLET, ORANGE)):
        x, y = lefts[i] + dx, 62 + i * 48
        body += path([(x, y), (x + widths[i], y), (x + widths[i], y + 36), (x, y + 36)], 18, colour)
        pts, r = play(x + 16, y + 8, 20)
        body += path(pts, r, DARK, 0.85)
    return svg(body)


def batch(place, front=None, w=124, h=84, dx=22, dy=36):
    """Three stacked cards. place(x, y) gives each card's play button as (x, y, size);
    front overrides it for the front card."""
    x0, y0 = 128 - (w + 2 * dx) / 2, 128 - (h + 2 * dy) / 2
    body = ""
    for i, colour in enumerate((BLUE, VIOLET, ORANGE)):
        x, y = x0 + i * dx, y0 + i * dy
        body += path([(x, y), (x + w, y), (x + w, y + h), (x, y + h)], 18, colour)
        px, py, s = (front if (front and i == 2) else place)(x, y)
        pts, r = play(px, py, s, 3.5 if s < 24 else 6)
        body += path(pts, r, DARK, 0.85)
    return svg(body)


VARIANTS = [
    ("Queue", [
        ("Q1 · top row +16 (now)", queue((16, 0, 0))),
        ("Q2 · top row +32", queue((32, 0, 0))),
        ("Q3 · staircase down", queue((32, 16, 0))),
        ("Q4 · staircase up", queue((0, 16, 32))),
        ("Q5 · middle row out", queue((0, 24, 0))),
        ("Q6 · getting shorter", queue((0, 0, 0), (144, 116, 88))),
    ]),
    ("Batch", [
        ("B1 · top left corner (now)", batch(lambda x, y: (x + 15, y + 9, 19))),
        ("B2 · top strip, centred", batch(lambda x, y: (x + 54, y + 8, 20))),
        ("B3 · top strip, right", batch(lambda x, y: (x + 92, y + 8, 20))),
        ("B4 · front one big and centred", batch(lambda x, y: (x + 15, y + 9, 19),
                                                 front=lambda x, y: (x + 50, y + 22, 40))),
        ("B5 · only the front one, centred", batch(lambda x, y: (-999, -999, 1),
                                                   front=lambda x, y: (x + 50, y + 22, 40))),
        ("B6 · front one bottom right", batch(lambda x, y: (x + 15, y + 9, 19),
                                              front=lambda x, y: (x + 88, y + 50, 24))),
    ]),
    ("Batch, every play button large", [
        # the cards step further down, so each one's large button shows above the next card
        ("L1 · all large, top of each card", batch(lambda x, y: (x + 50, y + 9, 30), w=124, h=74, dx=20, dy=48)),
        ("L2 · all large, front one centred", batch(lambda x, y: (x + 50, y + 9, 30), w=124, h=74, dx=20, dy=48,
                                                    front=lambda x, y: (x + 50, y + 20, 34))),
        # the cards step further right, so each button shows in the column left of the next card
        ("L3 · all large, fanned right", batch(lambda x, y: (x + 12, y + 26, 30), w=120, h=88, dx=38, dy=22)),
        ("L4 · all large, fanned right, front centred", batch(lambda x, y: (x + 12, y + 26, 30), w=120, h=88, dx=38, dy=22,
                                                              front=lambda x, y: (x + 46, y + 24, 40))),
    ]),
]


def page():
    rows = []
    for k, (name, items) in enumerate(VARIANTS):
        cells = ""
        for j, (label, s) in enumerate(items):
            gid = f"v{k}{j}"
            s = s.replace('id="tt"', f'id="{gid}"').replace("url(#tt)", f"url(#{gid})")
            cells += (f'<div class="opt"><div class="big">{s}</div><div class="small">'
                      f'<span class="d">{s}</span><span class="d s32">{s}</span><span class="d s16">{s}</span>'
                      f'</div><h3>{label}</h3></div>')
        rows.append(f"<h2>{name}</h2><div class='row'>{cells}</div>")
    return f'''<!DOCTYPE html><html><head><meta charset="utf-8"><title>Transcode logo variants</title>
<style>body{{font:14px Segoe UI,sans-serif;background:#f3f4f8;color:#1b1c26;margin:32px}}
.row{{display:flex;flex-wrap:wrap;gap:20px}}.opt{{background:#fff;border-radius:16px;padding:16px;width:220px}}
.big svg{{width:160px;height:160px;display:block;margin:0 auto 10px}}
.small{{display:flex;align-items:center;gap:8px}}.small span{{display:inline-flex;padding:5px;border-radius:8px;background:#e9eaf0}}
.small svg{{width:48px;height:48px}}.s32 svg{{width:32px;height:32px}}.s16 svg{{width:16px;height:16px}}
h3{{font-size:14px;margin:10px 0 0}}h2{{margin:28px 0 12px}}</style></head>
<body><h1>Transcode logo: Queue and Batch variants</h1>{"".join(rows)}</body></html>'''


if __name__ == "__main__":
    (OUT / "transcode-variants.html").write_text(page(), encoding="utf-8")
    print(OUT / "transcode-variants.html")
