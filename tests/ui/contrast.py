"""WCAG contrast of the theme's text colours (ui/qml/Theme.qml) over Studio's glass panels,
at every colour the backdrop can reach under them. Run it after changing a colour there:
    python tests/ui/contrast.py        (exit code 1 if text on a panel, card or selected row drops below 4.5:1)
The bare backdrop is listed for reference only: nothing but primary text is drawn on it."""
import sys

def hex3(h):
    h = h.lstrip('#')
    return tuple(int(h[i:i + 2], 16) / 255 for i in (0, 2, 4))

def over(top, alpha, bottom):
    return tuple(t * alpha + b * (1 - alpha) for t, b in zip(top, bottom))

def lum(c):
    f = lambda v: v / 12.92 if v <= 0.03928 else ((v + 0.055) / 1.055) ** 2.4
    r, g, b = (f(v) for v in c)
    return 0.2126 * r + 0.7152 * g + 0.0722 * b

def ratio(a, b):
    la, lb = lum(a), lum(b)
    return (max(la, lb) + 0.05) / (min(la, lb) + 0.05)

THEMES = {
    "light": dict(
        base=["#E6EAF6", "#F3EFF8"],
        glows=[("#4B5BFF", 0.20), ("#2F9BFF", 0.16), ("#FF7AC8", 0.12)],
        panel=("#FFFFFF", 0.72), card="#FFFFFF",
        text={"text": "#14161B", "text2": "#535966", "text3": "#666C78", "accent": "#4B5BFF", "accentSel": "#3C4BE0", "ok": "#127A43", "warn": "#9A5B00", "err": "#C22F2F"},
    ),
    "dark": dict(
        base=["#0E0F13", "#16151D"],
        glows=[("#7C89FF", 0.22), ("#5AB2FF", 0.14), ("#FF7AC8", 0.08)],
        panel=("#20222A", 0.72), card="#1E2026",
        text={"text": "#ECEEF2", "text2": "#A9AFBB", "text3": "#8E94A1", "accent": "#7C89FF", "accentSel": "#A5AEFF", "ok": "#3CC27D", "warn": "#F0A43A", "err": "#FF7A7A"},
    ),
}

failed = False
RULES = {"selected row": ("text", "text2", "accentSel"), "glass panel": None, "card": None}  # None: every colour

for name, t in THEMES.items():
    # Windows' Mica (what is behind the panels when it is on): its base colour, pulled as far
    # as a very dark or very bright wallpaper can pull it.
    backs = [hex3(c) for c in (("#DCE2EC", "#FAFAFA") if name == "light" else ("#141414", "#343434"))]
    for b in t["base"]:
        backs.append(hex3(b))
        for g, a in t["glows"]:
            backs.append(over(hex3(g), a, hex3(b)))
    panel_c, panel_a = t["panel"]
    soft = (hex3("#4B5BFF"), 0.11) if name == "light" else (hex3("#7C89FF"), 0.16)
    surfaces = {"selected row": [over(soft[0], soft[1], over(hex3(panel_c), panel_a, b)) for b in backs], "glass panel": [over(hex3(panel_c), panel_a, b) for b in backs], "bare backdrop": backs, "card": [hex3(t["card"])]}
    print(f"== {name}")
    for sname, colors in surfaces.items():
        row = []
        for tname, tc in t["text"].items():
            worst = min(ratio(hex3(tc), c) for c in colors)
            required = sname in RULES and (RULES[sname] is None or tname in RULES[sname]) and tname != "accent"  # accent is a fill, accentSel the text
            bad = worst < 4.5
            failed = failed or (bad and required)
            row.append(f"{tname} {worst:4.1f}{' !' if bad and required else ''}")
        print(f"  {sname:14} " + "  ".join(row))

# White text on the accent fill (primary buttons, the picked segment, selected text), at rest,
# hovered (Qt.lighter 1.08) and pressed (Qt.darker 1.15). Keep in step with Theme.accentFill.
import colorsys
def shade(h, f):
    hh, s, v = colorsys.rgb_to_hsv(*hex3(h))
    return colorsys.hsv_to_rgb(hh, s, min(1.0, v * f))
for name, fill in (("light", "#4B5BFF"), ("dark", "#4E5BE6")):
    states = {"rest": hex3(fill), "hovered": shade(fill, 1.08), "pressed": shade(fill, 1 / 1.15)}
    row = []
    for st, c in states.items():
        r = ratio((1.0, 1.0, 1.0), c)
        bad = r < 4.5
        failed = failed or bad
        row.append(f"{st} {r:4.1f}{' !' if bad else ''}")
    print(f"== {name} white on accentFill  " + "  ".join(row))

sys.exit(1 if failed else 0)
