# Reflekt Studio — UI design spec (M0)

Wireframes: [wireframes.html](wireframes.html) (open in a browser; tabs for every screen, light/dark toggle).

## Layout
```
┌ Title bar (Mica) ── scene tabs ─────────────────────── Quick | Advanced ── ⚙ ┐
│ Sidebar 240 │ Workspace (graph canvas or Quick form)        │ Inspector 340  │
│  Library    │                                               │  (properties,  │
│  My scenes  │                                               │   validation,  │
│  Scene Test │                                               │   JSON preview)│
├─────────────┴───────────────────────────────────────────────┴────────────────┤
│ Status bar: FFmpeg 8.1 · LGPL · NVENC ✓ AV1 ✗ · est. 412 MB · 0 errors / 1 warn │
└──────────────────────────────────────────────────────────────────────────────┘
```
- Three columns; sidebar and inspector collapse (Ctrl+B / Ctrl+I). Min window 1100×700; below 1280 px the inspector overlays the canvas.
- 8-pt grid: spacing tokens 4, 8, 12, 16, 24, 32, 48. Radii: 6 (controls), 10 (cards/nodes), 14 (panels).
- Only the window backdrop uses system Mica (Win 11) — panels are solid translucent fills on top, so blur never stacks. Fallback (Win 10 / disabled transparency / macOS later): solid `--bg`.

## Colour tokens
| Token | Light | Dark | Use |
|---|---|---|---|
| `--bg` | #F3F4F7 | #15161A | window fallback |
| `--surface` | rgba(255,255,255,.72) | rgba(32,34,40,.72) | panels on Mica |
| `--surface-solid` | #FFFFFF | #1E2026 | inspector, menus |
| `--border` | rgba(15,20,30,.10) | rgba(255,255,255,.08) | hairlines |
| `--text` | #14161B | #ECEEF2 | primary text (≥ 12:1) |
| `--text-2` | #5A606C | #A3A9B5 | secondary (≥ 4.5:1) |
| `--accent` | #4B5BFF | #7C89FF | primary actions, focus ring |
| `--pin-video` | #2F9BFF | #5AB2FF | video pins/links |
| `--pin-audio` | #1FB57A | #3FD69A | audio pins/links |
| `--pin-data` | #A06BFF | #B994FF | muxer→output, post-process |
| `--ok` / `--warn` / `--err` | #1E9E5A / #C77700 / #D93B3B | #3CC27D / #F0A43A / #FF6B6B | validation |

Focus: 2 px `--accent` ring offset 2 px on every focusable element; never colour-only status (icons + text).

## Typography
Segoe UI Variable (Windows) / system UI elsewhere; scale follows OS text scaling.
Display 24/32 semibold · Title 18/24 semibold · Body 14/20 · Caption 12/16 · Mono (JSON, logs) Cascadia Mono 12/18.

## Components
Button (primary/secondary/ghost), Segmented control (Quick|Advanced, Light/Dark/System), Slider with labelled stops, Toggle, Dropdown with search, Token field (filename tokens), Card (library), Node (header with type colour stripe, pins, status badge), Pin + Link (bezier, coloured by media type, dashed while dragging, red + tooltip when incompatible), Inspector section (collapsible), Validation chip, Log row (phase badge + level colour), Mini-map, Command palette (Ctrl+K / right-click on canvas), Toast, Diff view (two-column JSON with changed keys highlighted).

## Motion
120 ms ease-out for hovers/press, 200 ms for panel transitions, spring for node snapping. Respects "reduce motion" (OS setting) → no animation.

## Accessibility
Full keyboard graph editing: Tab cycles nodes, arrow keys move (Shift = 8 px grid), Enter opens inspector, `C` starts a connection from the focused pin and arrow keys pick target. Screen-reader names on every node/pin ("HEVC NVENC encoder, video in connected to Video input").

## Localisation
All strings through `qsTr()` (or equivalent); EN + TR shipped. Layouts allow +35 % text growth (Turkish strings are often longer).
