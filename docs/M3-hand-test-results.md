# M3 hand test: Reflekt Studio + live sync, plus M2 leftovers (HDR, mono)

Run 2026-10-17 23:34 – 2026-10-18 00:08 with the installed build of commit 759d139 (Studio
`C:\Program Files\Reflekt\bin\ReflektStudio.exe`, plug-in in MediaCore\Reflekt). Premiere was started normally (Start
menu). **Studio was only ever started by Premiere's "Open in Reflekt Studio…" button**, never from a shell, so all
scene writes went to the real `%LOCALAPPDATA%\Reflekt`. I confirmed no Packages\…\LocalCache copy of the scene files
was created. Logs: `Adobe_Premiere_Pro-20261017-233826.log`, `Reflekt_Studio-20261017-233835.log`.
Screenshots and outputs: `C:\Users\kutay\Videos\reflekt-m3-test\` (`shots\`, `C_hdr10_pq.mp4`, `D_mono_x264.mp4`).

## Summary

| Item | Result |
|------|--------|
| A1 Mica / theme | **FAIL (Light)**, Dark OK, Windows-mode flip not done |
| A2 Advanced canvas | PASS, except **Ctrl+Y** and palette search ranking |
| A3 Inspector | PASS (finding: Tab inside Description inserts `\t`) |
| A4 Quick mode | PASS |
| A5 Keyboard only | **FAIL (focus rings)**, shortcuts PASS |
| A6 Türkçe | PASS (finding: language switch resets log level; some strings untranslated) |
| B1 New scene appears in Premiere | PASS (after Refresh) |
| B2 Open in Reflekt Studio | **PARTIAL**: switches scene, does not come to front |
| B3 cq change → Refresh → summary | PASS |
| B4 Concurrent edit | **PARTIAL**: works when the revision changes; silent overwrite when only the content changes |
| C Real HDR10 (PQ) | PASS: Y = 511 for 100-nit white (target ≈ 509) |
| D Mono | PASS: 1 channel, both L and R content present |

## A. Studio by hand

**A1 Mica / theme: FAIL (Light theme)**
- Settings shows "Mica backdrop active". Dark theme looks right: dark title bar, dark panes.
- **Light**: sidebar, tab bar and top bar turn light, but the **content area stays black** while its text turns dark grey.
  "Settings", the labels and the FFmpeg version values are almost invisible. The **title bar stays dark**. In the
  Theme popup, the selected item ("Light") is white-on-white. Screenshot: `shots\A1-light-theme-black-content.jpg`.
- Steps: Settings → Theme → Light.
- Theme combo: a second mouse click on a popup item didn't register; arrow keys + Enter worked.
- **Not done:** flipping Windows' own dark mode while Studio is open. That's a Windows system setting, which I don't
  change; please do this sub-step by hand.

**A2 Advanced mode: PASS, with 2 failures**
- Snap: PASS. A 7 px drag moved the node about 11.6 px, one grid step at 116 %.
- Wheel zoom: PASS (116 % → 130 %). Pan by dragging empty canvas: PASS. Mini-map click recentres: PASS.
  **F** fits the graph: PASS.
- Right-click on empty canvas opens the palette: PASS.
- **Palette search "scale" → Enter adds `alphaextract`, not a scale filter.** The results are alphaextract (description
  contains "gray*scale*"), epx, hqx, super2xsai, xbr, zscale. The plain `scale` filter isn't offered at all. I used
  `zscale` for the rest of the test.
- Drag vin.out → zscale.in: green dashed hint, link made: PASS. Drag zscale.out → venc.in: link made, and it replaced
  vin → venc: PASS.
- Drag aac.out → venc.in: red dashed hint, red border, and the toast "Filters and encoders take video or audio from an
  input or a filter."; no link: PASS. Screenshot of the canvas after the drop is in the session.
- Clicking a linked input pin disconnects it: PASS (tooltip "in – click to disconnect"; venc then shows a ! badge).
- Delete: PASS. Ctrl+Z restores: PASS. **Ctrl+Y does nothing: FAIL** (tried twice, canvas focused). Ctrl+Shift+Z and
  the Redo button work.

**A3 Inspector: PASS**
- venc cq 19 → 23 updates the node text and the estimate (96 → 61 MB/min). Preset p6 → p5: PASS.
- The options filter "cq" narrows the *unset* options; options that are already set (preset, tune, profile, rc, …)
  always stay listed. Probably intended, but it looks like the filter isn't working.
- Custom option `b_ref_mode` = `middle` is recognised and becomes a typed dropdown: PASS.
- "Will send" JSON updates live (`b_ref_mode: middle`, `cq: 23`, `preset: p5`): PASS.
- mux Metadata → Title "M3 sync test": PASS.
- No node selected → description edited: PASS, but **Tab inside the Description box inserts a literal tab**. The JSON
  showed `"…CQ 23 p5.\t"`. This is also a keyboard trap for A5.
- Minor: the inspector keeps the previous node's scroll position when you select another node (mp4 opened scrolled to
  the middle).
- Minor: libx264 shows "hvc1" as the Codec tag placeholder.

**A4 Quick mode: PASS**
- On a scene edited in Advanced, Quick shows "Custom: … edited in Advanced mode … Re-apply Quick settings". Clicking a
  platform then changes only the caption until you press Re-apply. After Re-apply on Discord: ≈ 14 MB/min,
  `h264_nvenc 1720k · aac 96k · mp4`, 1280×720.
- Quality slider → ≈ 9.0 MB/min, 1104k: PASS. The Speed slider changes its label ("Smallest file"), but the
  estimate and result line don't change (the preset isn't shown in the result line).
- HDR10 (PQ) → `hevc_nvenc … 10-bit`, with "HDR needs 10-bit HEVC, so HEVC is used instead of H.264": PASS.
  GPU off → `libx265 … 10-bit`: PASS. Minor: the selected HDR chip's label is low-contrast.

**A5 Keyboard only: FAIL (focus visibility), shortcuts PASS**
- Tab from the sidebar search: the next several Tabs show **no visible focus** (sidebar scene list, tabs, Quick
  controls). Typing a letter after them didn't land anywhere visible. Only the top-bar buttons (Undo, Save) draw a
  focus outline; the inspector fields get none.
- Ctrl+1 / Ctrl+2 switch Quick / Advanced: PASS.
- Ctrl+S saves (rev 6 → 7): PASS.
- F5 opens Scene Test and runs it: PASS (300 frames, libx265 HDR 720p, 4.7 fps).
- Ctrl+N creates "New scene (Quick)": PASS. Note that it is **saved to the library immediately** (count 17 → 18), so
  abandoned new scenes pile up.

**A6 Türkçe: PASS, with findings**
- The UI switches live, with no blank labels: sidebar, tabs, top bar ("Hızlı / Gelişmiş / Geri al / Yinele /
  Kaydedildi"), settings, inspector and status bar.
- Still English in Turkish mode: the Quick platform chips (YouTube, Twitch / stream archive, Discord (small file),
  Shorts / TikTok / Reels, Gameplay archive, Master / intermediate, Audio only) and the node titles (Video input,
  Audio input). FFmpeg option help text is English, which is expected.
- **Bug: switching the language changed Logging → Detail from Info to Errors** (seen in Turkish as "Hatalar", and still
  "Errors" after switching back to English). I set it back to Info by hand.
- Switched back to English: OK.

**Other**
- The sidebar context menu in dark theme has light-grey text on white (low contrast).
- Studio's log has about 30 `ERROR [ffmpeg] … qsv / amf / mf …` lines at every start, from hardware-encoder probing.
  Consider logging these at DEBUG.

## B. Live sync with Premiere

- **B1: PASS.** Duplicated "YouTube 1080p60 · NVENC HEVC (SDR)", renamed it "Sync test", and saved with Ctrl+S (rev 2).
  Premiere's Scene dropdown didn't list it until **Refresh**; after Refresh it did (between Shorts and Twitch). The log
  shows `scene store rescanned: 17 scene(s)`.
- **B2: PARTIAL.** "Open in Reflekt Studio" with Studio already running: Studio **switches to the selected scene** (its
  window title changed to "Archive · FFV1 lossless — Reflekt Studio" when I picked that scene in Premiere), but it
  **does not come to the front**. The foreground window stays Premiere, checked with GetForegroundWindow. Premiere logs
  `selector ParamButton -> 29`; Studio's log has nothing for the request. Likely Windows' foreground lock: the plug-in
  should call `AllowSetForegroundWindow(studioPid)` before signalling, or Studio should use the activation token. The
  first launch (Studio not running) opened on the right scene.
- **B3: PASS.** Selected "Sync test" in Premiere (summary CQ 23). Changed cq to 26 in Studio and saved. The summary
  still showed CQ 23 (no "scene changed — press Refresh" hint), and after Refresh it showed
  `hevc_nvenc CQ 26 10-bit · aac 320k · mp4`.
- **B4: PARTIAL.**
  - Studio had an unsaved change. I edited the same file in Notepad (description → "…edited in Notepad.", revision
    unchanged at 4) and saved. Studio showed **no banner**. Ctrl+S in Studio then **silently overwrote** the Notepad
    edit (file became rev 5 with Studio's content). The Notepad version survives only in `history\…\4.json`.
    Screenshot: `shots\B4-no-banner-after-notepad-edit.jpg`.
  - Same again, but this time Notepad also bumped `"revision": 5 → 6` (what a second Studio would do). Saving in Studio
    now shows the banner "This scene was changed elsewhere (Premiere, another window) while you were editing it.",
    with **Load their version / Keep mine**, and Studio stays unsaved: PASS. "Load their version" loaded rev 6.
    Screenshot: `shots\B4-banner-on-revision-conflict.jpg`.
  - So conflicts are detected only at save time, and only by revision number. An external edit that leaves the
    revision alone (Notepad, scripts, sync tools) is overwritten silently. Suggest also comparing mtime or a content
    hash, and showing the banner when the watcher fires, not only on save. The sidebar revision badge also went stale
    (showed r5 while the file was r6).
  - Two Studio windows could not be tested: Studio is single-instance, and a second launch hands over to the first.

## C. M2 leftover: real HDR (PASS)

- New sequence from the 1080p60 clip; Sequence Settings → Color Management → **Direct PQ (HDR)** (working and output
  Rec. 2100 PQ), Graphics White Override **100 (63 % HLG, 51 % PQ)**. A white (#FFFFFF) Color Matte on V2 from about
  0.3 to 5.3 s.
- Exported with the library scene "YouTube 4K60 HDR10 (PQ) · NVENC HEVC". The scene upscales to 2160p. Log:
  `(1920x1080, 600 frames, 32-bit, hdr=pq …)`,
  `open hevc_nvenc p010le 3840x2160 60/1 fps range=tv matrix=bt2020nc primaries=bt2020 trc=smpte2084`,
  `export finished: 600 frames … in 32.27 s (pull (colour-managed), 18.6 fps incl. Premiere rendering)`.
- ffprobe: `hevc Main 10, yuv420p10le, 3840x2160, color_range=tv, color_space=bt2020nc, color_transfer=smpte2084,
  color_primaries=bt2020`. Mastering-display metadata (BT.2020 primaries, D65, 0.0001–1000 nits) and CLL
  MaxCLL 1000 / MaxFALL 400 are present on the stream and on every frame.
- Pixel at (100,100): the 1×1 crop in the brief fails for 4:2:0 ("Invalid … size"), so I used `crop=2:2:100:100`.
  - At 1 s and 3 s: **Y = 511, 511, 511, 511, U = 512, V = 512.**
  - Expected for 100 nits: PQ 0.5081 → Y ≈ 509.1. 511 decodes to E = 0.5103 → **102.2 nits** (+2 codes, about
    0.1 dB). Chroma is exactly neutral. For comparison, 203 nits would be Y ≈ 573.
- This also exercises the **pull (colour-managed)** path, which M2 never covered.

## D. M2 leftover: mono (PASS)

- No library scene uses x264, and every AAC library scene fixes `channelLayout: "stereo"`, so a Mono export with them
  would still be 2 channels. Built "Mono test x264" in Studio: Quick → Discord → GPU off gives `libx264 1720k ·
  aac 96k`; then Advanced → aac → Channels = **Same as the sequence**.
- Original stereo sequence (L = 440 Hz, R = 660 Hz), Premiere Audio → Channels **Mono**. Log:
  `audio mono`, `open aac fltp 48000 Hz mono`, `export finished: 600 frames … 7.87 s (push, 76.2 fps)` (8-bit render).
- ffprobe: `h264 High 1280x720, 600 frames; aac LC 48000 Hz channels=1 channel_layout=mono 96 kb/s`.
- Content: the 440 Hz band is −27.1 dB and the 660 Hz band −27.1 dB (an off-tone 550 Hz band is −45.0 dB); overall
  RMS is −24.1 dBFS. **Both source channels are present at equal level** (an L+R downmix at −6 dB each). I didn't
  listen by ear.

## Left behind

- Test scenes in the library: "Sync test" (rev 7, now libx265 HDR from the A4 test), "Mono test x264" (rev 2).
  Delete them when done.
- The project ReflektM2 gained a PQ sequence and the "White100" matte (not saved).
- Notepad is still open (minimised) on the Sync test file; close it without saving.
- Studio settings are back to Theme = Follow Windows, Language = English, Log detail = Info.
