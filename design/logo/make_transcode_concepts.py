"""Transcode logo ideas that show what it does: one video file re-encoded into another,
many at a time, from watched folders. Studio's tile and colours, one idea each.

    python design/logo/make_transcode_concepts.py  -> design/logo/transcode-concepts.html
"""
import math
import pathlib

from make_logos import B_TILE, rounded_polygon
from make_transcode_logos import BLUE, ORANGE, VIOLET, option_through, svg

OUT = pathlib.Path(__file__).parent
DARK = B_TILE[1]
WHITE = "#FFFFFF"


def fill(d, colour, opacity=1.0, extra=""):
    o = f' fill-opacity="{opacity}"' if opacity < 1 else ""
    return f'  <path d="{d}" fill="{colour}"{o}{extra}/>\n'


def play(cx, cy, size, colour=DARK, opacity=0.85, r=4):
    """A play button centred on its centroid at (cx, cy), size tall."""
    tw = size * 0.88
    x = cx - tw / 3
    return fill(rounded_polygon([(x, cy - size / 2), (x + tw, cy), (x, cy + size / 2)], r), colour, opacity)


def file_shape(x, y, w, h, fold=28, r=14):
    """A document with its top-right corner folded."""
    return [(x, y), (x + w - fold, y), (x + w, y + fold), (x + w, y + h), (x, y + h)], [r, 4, 4, r, r]


def concept_file():
    """File to file: a blue file becomes an orange one; where they overlap they mix."""
    a, ra = file_shape(54, 50, 104, 132)
    b, rb = file_shape(98, 74, 104, 132)
    da, db = rounded_polygon(a, ra), rounded_polygon(b, rb)
    return svg(f'''  <defs><clipPath id="cf"><path d="{da}"/></clipPath></defs>
''' + fill(da, BLUE) + fill(db, ORANGE) + fill(db, VIOLET, extra=' clip-path="url(#cf)"'))


def concept_convert():
    """Convert: a blue clip, two chevrons, an orange clip: in one format, out another."""
    def card(x, colour):
        return fill(rounded_polygon([(x, 92), (x + 72, 92), (x + 72, 164), (x, 164)], 16), colour)
    chev = ""
    for x in (112, 136):
        chev += f'  <path d="M{x} 110 L{x + 14} 128 L{x} 146" fill="none" stroke="{VIOLET}" stroke-width="10" stroke-linecap="round" stroke-linejoin="round"/>\n'
    return svg(card(30, BLUE) + play(66, 128, 26) + chev + card(162, ORANGE) + play(198, 128, 26))


def concept_swap():
    """Swap: two arrows passing each other, blue one way, orange back."""
    def arrow(y, right, colour):
        # shaft from 60 to 196, head 40 long and 56 tall
        if right:
            pts = [(56, y - 12), (160, y - 12), (160, y - 30), (204, y), (160, y + 30), (160, y + 12), (56, y + 12)]
        else:
            pts = [(200, y - 12), (96, y - 12), (96, y - 30), (52, y), (96, y + 30), (96, y + 12), (200, y + 12)]
        return fill(rounded_polygon(pts, [12, 0, 5, 6, 5, 0, 12]), colour)
    return svg(arrow(96, True, BLUE) + arrow(160, False, ORANGE))


def concept_shrink():
    """Shrink: corner marks closing in on a smaller orange clip: the same video, a smaller file."""
    marks = ""
    for sx, sy in ((1, 1), (-1, 1), (1, -1), (-1, -1)):
        cx, cy = 128 - sx * 78, 128 - sy * 70
        marks += (f'  <path d="M{cx} {cy + sy * 34} V{cy} H{cx + sx * 34}" fill="none" stroke="{BLUE}" '
                  f'stroke-width="14" stroke-linecap="round" stroke-linejoin="round"/>\n')
    clip = fill(rounded_polygon([(88, 96), (168, 96), (168, 160), (88, 160)], 14), ORANGE)
    return svg(marks + clip + play(128, 128, 30))


def concept_folder():
    """Watch folder: a blue folder with an orange play badge: drop files in, they come out encoded."""
    folder = rounded_polygon([(48, 70), (108, 70), (124, 88), (208, 88), (208, 186), (48, 186)], [14, 6, 6, 14, 14, 14])
    front = rounded_polygon([(48, 106), (208, 106), (208, 186), (48, 186)], 14)
    return (svg(fill(folder, BLUE, 0.7) + fill(front, BLUE)
                + f'  <circle cx="176" cy="172" r="40" fill="{ORANGE}" stroke="{DARK}" stroke-width="10"/>\n'
                + play(176, 172, 32)))


def concept_gear():
    """Engine: a violet cog with a play button in it: the encoder at work."""
    pts, teeth = [], 8
    for i in range(teeth):
        a = 2 * math.pi * i / teeth
        for da, r in ((-0.20, 64), (-0.13, 82), (0.13, 82), (0.20, 64)):
            pts.append((128 + r * math.cos(a + da), 128 + r * math.sin(a + da)))
    gear = rounded_polygon(pts, 4)
    return svg(fill(gear, VIOLET) + f'  <circle cx="128" cy="128" r="44" fill="{DARK}"/>\n'
               + play(128, 128, 40, ORANGE, 1, 5))


def concept_stack_convert():
    """Batch convert: three blue clips on the left become one row of orange ones on the right."""
    out = ""
    for i in range(3):
        y = 72 + i * 40
        out += fill(rounded_polygon([(40, y), (100, y), (100, y + 30), (40, y + 30)], 10), BLUE, 1 - i * 0.2)
        out += fill(rounded_polygon([(156, y), (216, y), (216, y + 30), (156, y + 30)], 10), ORANGE, 1 - i * 0.2)
    out += f'  <path d="M116 128 H138 M128 114 L142 128 L128 142" fill="none" stroke="{WHITE}" stroke-width="10" stroke-linecap="round" stroke-linejoin="round"/>\n'
    return svg(out)


# ---------- variants of T, "Batch convert" ----------

def bar(x, y, w, h, colour, opacity=1.0, r=None):
    return fill(rounded_polygon([(x, y), (x + w, y), (x + w, y + h), (x, y + h)], h / 2 if r is None else r), colour, opacity)


def arrow_right(cx, cy, colour=WHITE, w=10):
    return (f'  <path d="M{cx - 12} {cy} H{cx + 10} M{cx} {cy - 14} L{cx + 14} {cy} L{cx} {cy + 14}" fill="none" '
            f'stroke="{colour}" stroke-width="{w}" stroke-linecap="round" stroke-linejoin="round"/>\n')


def t_solid():
    """Rows: three blue clips, an arrow, three orange clips, all solid."""
    out = ""
    for i in range(3):
        y = 76 + i * 38
        out += bar(36, y, 66, 28, BLUE, r=10) + bar(154, y, 66, 28, ORANGE, r=10)
    return svg(out + arrow_right(128, 128))


def t_gradient():
    """Through: each file is one bar that turns from blue to orange as it passes through."""
    return option_through()


def t_progress():
    """Progress: three files part-way through: the top one done, the middle half-way, the bottom waiting."""
    out = ""
    for i, done in enumerate((1.0, 0.55, 0.0)):
        y = 73 + i * 40
        out += bar(48, y, 160, 30, BLUE)
        if done:
            out += bar(48, y, max(30, 160 * done), 30, ORANGE)
    return svg(out)


def t_stacks():
    """Stacks: a stack of blue clips, two chevrons, a stack of orange clips."""
    def stack(x0, colour):
        o = ""
        for i, op in enumerate((0.45, 0.7, 1.0)):
            x, y = x0 + i * 10, 84 + i * 16
            o += fill(rounded_polygon([(x, y), (x + 58, y), (x + 58, y + 44), (x, y + 44)], 10), colour, op)
        return o
    chev = "".join(f'  <path d="M{x} 114 L{x + 12} 130 L{x} 146" fill="none" stroke="{VIOLET}" stroke-width="9" stroke-linecap="round" stroke-linejoin="round"/>\n'
                   for x in (116, 134))
    return svg(stack(34, BLUE) + chev + stack(158, ORANGE))


def t_down():
    """Downward: three blue clips side by side above, an arrow down, three orange clips below."""
    out = ""
    for i in range(3):
        x = 56 + i * 52
        out += bar(x, 58, 40, 44, BLUE, r=10) + bar(x, 154, 40, 44, ORANGE, r=10)
    out += (f'  <path d="M128 112 V140 M114 128 L128 142 L142 128" fill="none" stroke="{WHITE}" stroke-width="10" '
            'stroke-linecap="round" stroke-linejoin="round"/>\n')
    return svg(out)


def t_meet():
    """Meet: blue rows from the left run into orange rows from the right; they mix where they meet."""
    out = ""
    for i, (split) in enumerate((120, 136, 112)):
        y = 73 + i * 40
        out += bar(40, y, split - 40 + 14, 30, BLUE) + bar(split, y, 216 - split, 30, ORANGE)
        out += fill(rounded_polygon([(split, y), (split + 14, y), (split + 14, y + 30), (split, y + 30)], 0), VIOLET)
    return svg(out)


BATCH_VARIANTS = [("T1 · solid rows", t_solid), ("T2 · through (blue to orange)", t_gradient),
                  ("T3 · progress", t_progress), ("T4 · stacks", t_stacks),
                  ("T5 · top to bottom", t_down), ("T6 · meet in the middle", t_meet)]


CONCEPTS = [("File to file", concept_file), ("Convert", concept_convert), ("Swap", concept_swap),
            ("Shrink", concept_shrink), ("Watch folder", concept_folder), ("Engine", concept_gear),
            ("Batch convert", concept_stack_convert)]


def page():
    cells = ""
    for k, (name, make) in enumerate(CONCEPTS):
        s = make().replace('id="tt"', f'id="c{k}"').replace("url(#tt)", f"url(#c{k})")
        letter = chr(ord("N") + k)
        cells += (f'<div class="opt"><div class="big">{s}</div><div class="small"><span class="d">{s}</span>'
                  f'<span class="d s32">{s}</span><span class="d s16">{s}</span></div>'
                  f'<h3>{letter} · {name}</h3><p>{make.__doc__.split(": ", 1)[1]}</p></div>')
    vcells = ""
    for k, (name, make) in enumerate(BATCH_VARIANTS):
        s = make().replace('id="tt"', f'id="v{k}"').replace("url(#tt)", f"url(#v{k})")
        vcells += (f'<div class="opt"><div class="big">{s}</div><div class="small"><span class="d">{s}</span>'
                   f'<span class="d s32">{s}</span><span class="d s16">{s}</span></div>'
                   f'<h3>{name}</h3><p>{make.__doc__.split(": ", 1)[1]}</p></div>')
    cells = cells + "</div><h2>Batch convert, variants</h2><div class='row'>" + vcells
    return f'''<!DOCTYPE html><html><head><meta charset="utf-8"><title>Transcode logo ideas</title>
<style>body{{font:14px Segoe UI,sans-serif;background:#f3f4f8;color:#1b1c26;margin:32px}}
.row{{display:flex;flex-wrap:wrap;gap:20px}}.opt{{background:#fff;border-radius:16px;padding:16px;width:240px}}
.big svg{{width:170px;height:170px;display:block;margin:0 auto 10px}}
.small{{display:flex;align-items:center;gap:8px}}.small span{{display:inline-flex;padding:5px;border-radius:8px;background:#e9eaf0}}
.small svg{{width:48px;height:48px}}.s32 svg{{width:32px;height:32px}}.s16 svg{{width:16px;height:16px}}
h3{{font-size:15px;margin:10px 0 4px}}p{{margin:0;color:#555;line-height:1.4}}</style></head>
<body><h1>Transcode logo ideas: what it does</h1><div class="row">{cells}</div></body></html>'''


if __name__ == "__main__":
    (OUT / "transcode-concepts.html").write_text(page(), encoding="utf-8")
    print(OUT / "transcode-concepts.html")
