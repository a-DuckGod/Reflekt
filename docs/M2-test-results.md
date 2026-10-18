# M2 test results — Premiere Pro 26.5.2 / Media Encoder 2026

Run on 2026-10-17 (02:10–02:45) on the dev PC (i7-8700K, RTX 3080 Ti, Windows 11 build 29683), following
[M2-test-checklist.md](M2-test-checklist.md) sections 1–7. Section 8 (HDR) was skipped: no HDR sequence was available.
The tests were driven through the real Premiere/AME UI. Every output was checked with
`third_party\ffmpeg\bin\ffprobe.exe` and `ffmpeg` (crop + area-scale to 1×1, written to a file).
Logs: `%LOCALAPPDATA%\Reflekt\logs\Adobe_Premiere_Pro-20261017-022721.log`, `Adobe_Media_Encoder-20261017-023232.log`
(and `…-021358.log` / `…-021924.log` for the two blocked attempts below).

**Bottom line:** every checklist item 1–7 passes, but only with two code fixes and one environment workaround. Out of
the box, on this PC, Reflekt could not export from Premiere at all (B1, B2), and 5.1 was silently exported as stereo (B3).

## Blocking problems found (and how testing got past them)

| # | Problem | Evidence | What was done | Status |
|---|---------|----------|---------------|--------|
| B1 | **FFmpeg DLL name clash.** `C:\Program Files\FFmpeg 8\` (avutil 60.8 / avcodec 62.11) is on the machine PATH, and another plug-in loads it into Premiere first (Voukoder Pro disappears from the Format list once it is removed from PATH). Windows then binds Reflekt's `avcodec-62.dll` imports to the *already loaded* `avutil-60.dll`, which lacks newer symbols. The Reflekt section shows "Reflekt core not available: FFmpeg libraries not found…" | log `…-021358.log`: `C:\Program Files\Reflekt\bin\ffmpeg (failed to load avcodec-62.dll, error 127)`; `Get-Process` modules: `avutil-60.dll C:\Program Files\FFmpeg 8\avutil-60.dll 60.8.100` | **Workaround only, not fixed:** Premiere and AME were relaunched with every `*ffmpeg*` folder removed from that process's PATH. After that, Reflekt loaded `n8.1.3` from `C:\Program Files\Reflekt\bin\ffmpeg`. | **OPEN, needs a real fix.** `LoadLibraryEx` by full path does not help, because the loader reuses same-named modules for dependencies. Options: build the private FFmpeg with `--build-suffix=-rk` (e.g. `avutil-rk-60.dll`), or use an activation context/manifest. This will hit any user who has another FFmpeg-8 plug-in (Voukoder, Influx, …). |
| B2 | **Every export with audio failed:** "Unknown export failure". Premiere 26 stores the standard `ADBEAudioRatePerSecond` as an **int** param (`ParamType 2`, value 48000 in a saved `.epr`). `render.cpp` read `value.floatValue`, which reinterprets those bits as a denormal (> 0, so the 48000 fallback never applies), and the cast gives `sample_rate = 0`. | log `…-021924.log`: `ERROR audio input 0: layout 'stereo' does not match 2 channels`, then `[host] Reflekt: ` (empty message); preset XML `<ParamType>2</ParamType><ParamValue>48000</ParamValue>…ADBEAudioRatePerSecond` | **Fixed** in `plugin/src/render.cpp`: read `floatValue`, fall back to `intValue` when it is not a sane rate (1000–768000). Rebuilt, `tests\prm_host\run.ps1` still passes ("all plug-in harness checks passed"), reinstalled. | Fixed (uncommitted) |
| B3 | **5.1 silently exported as stereo.** Premiere 26 stores `ADBEAudioNumChannels` as a channel **count** (5.1 → `6`; stereo → 2, mono → 1), not `kPrAudioChannelType_51` (= 3). The plug-in mapped 6 to stereo. | `.epr` saved with 5.1: `<ParamValue>6</ParamValue>…ADBEAudioNumChannels`; log `02:29:55 … audio stereo` while the UI showed 5.1 | **Fixed** in `plugin/src/render.cpp`: treat both `3` and `6` as 5.1. Rebuilt, reinstalled, re-tested (section 5). | Fixed (uncommitted) |

Code changes (both in `plugin/src/render.cpp`, ~lines 262–269) are not committed. The mock host should be updated to
store these params the way Premiere 26 does (int rate, channel count), so the harness catches B2/B3.

## Results by checklist item

Test media: 10 s 1920×1080 60p clip (testsrc2, **solid red top 120 rows, solid blue bottom 120 rows** for orientation,
stereo 440/660 Hz). Sequence created from the clip (1080p60, stereo). Markers "Intro" @ 00:00:00:00 and
"Second" @ 00:00:05:00. For 5.1: a 6-channel clip with a different tone per channel, set to 5.1 via Modify → Audio
Channels, then a sequence created from it (5.1 master).

| Item | Check | Result | Evidence |
|------|-------|--------|----------|
| 1 | Project + 10 s sequence + 2 named markers | PASS | Project `C:\Users\kutay\Downloads\aDuckAdobe\Videos\ReflektM2.prproj`; markers visible on the ruler and named via the marker dialog |
| 2.2 | **Reflekt** in the Format list | PASS | Listed between QuickTime and Targa, in Premiere and in AME |
| 2.3 | Video/Audio sections + Reflekt section (Scene, Summary, Open in Reflekt Studio…, Refresh) | PASS (with findings F1, F2) | All four controls present. Frame size/rate/field order/aspect and sample rate/channels/sample size are present. |
| 2.4 | Scene list contains "YouTube 1080p60 · NVENC HEVC (SDR)" (seeded) | PASS | log: `seeded library scene youtube-1080p60-nvenc-hevc.json`; the dropdown shows it (and later the 5.1 test scene too) |
| 2.5 | Summary ≈ `hevc_nvenc CQ 19 10-bit · aac 320k · mp4 — ✓ ready` | PASS | Exactly `hevc_nvenc CQ 19 10-bit · aac 320k · mp4 — ✓ ready`; also echoed in the Output summary |
| 2.6 | Output name ends in .mp4 | PASS | `source_topred_bottomblue.mp4` after selecting Reflekt |
| 3.2 | Progress bar moves, export finishes without error | PASS (after B1, B2) | progress dialog 6 % → done; `t3_basic.mp4` |
| 3.3a | Picture right way up | **PASS** (default bottom-up assumption is correct; `REFLEKT_PR_TOPDOWN` not needed) | top strip RGB `255 25 0` (red), bottom strip `0 16 255` (blue) |
| 3.3b | Colours normal | PASS | Reflekt vs Premiere's own H.264 export of the same sequence (decoded as BT.709): red `255 24 0` vs `255 24 0`, green `0 217 0` vs `0 216 0`, yellow `255 241 0` vs `255 240 0`. The shift from pure red comes from Premiere reading the untagged BT.601 test clip as BT.709, not from Reflekt. Tags: `color_range=tv color_space=bt709 color_transfer=bt709 color_primaries=bt709` |
| 3.3c | Audio present | PASS | `aac LC 48000 Hz stereo`, RMS −21 dBFS in both channels |
| 3.3d | 2 chapters named Intro / Second | PASS | `chapter id=0 start=0 end=5.000 title=Intro`, `id=1 start=5.000 end=10.000 title=Second` |
| 3.4 | Export time / fps | PASS | `export finished: 600 frames, 480000 audio samples in 13.53 s (push, 44.3 fps incl. Premiere rendering)`; core `600 video frames in 13.01 s (46.1 fps)` |
| 4 | Cancel halfway → cancelled, no partial file | PASS (with finding F3) | cancelled at 45 %; log `removed partial file …source_topred_bottomblue_1.mp4`, `export cancelled`; folder had no leftover file |
| 5 | 5.1 → 6-channel audio, C and LFE in the right speakers | **PASS after B3 fix** | See the 5.1 table below. Needs a scene whose AAC node is `channelLayout: "5.1"` (see F4). |
| 6.1–6.2 | Send to Media Encoder: queue shows Reflekt + same summary | PASS | Queue row Format **Reflekt**, status Ready; Reflekt tab summary `hevc_nvenc CQ 23 10-bit · aac 320k · mp4 — ✓ ready` (same as Premiere after the item-7 edit) |
| 6.3 | AME encode completes, file OK | PASS | `t6_ame_queue.mp4`: 600/600 frames, 2 chapters, orientation OK; AME log `push, 51.2 fps`, 11.72 s |
| 6.4 | Save AME/Premiere preset, apply to a new queue item, encode | PASS | Preset `ReflektM2-PrDiag.epr` (saved while the library scene had CQ 19) applied in AME after the library was changed to CQ 23: the item's summary shows **CQ 19**, and the output bitrate is 25.6 Mb/s (same as CQ 19 runs) vs 18.4 Mb/s for the CQ 23 run. So the snapshot inside the preset is used. AME log `push, 54.7 fps`, 10.97 s |
| 7 | Edit scene `"cq": "19"` → `"23"`, press Refresh, Summary shows CQ 23 | PASS | Summary before Refresh `CQ 19`, after `hevc_nvenc CQ 23 10-bit · aac 320k · mp4 — ✓ ready`; the Output panel also updated. The next encode used CQ 23 (18.4 Mb/s). The scene file was restored to CQ 19 afterwards. |
| 8 | HDR | NOT RUN | No HDR sequence available |

### Outputs (`C:\Users\kutay\Videos\reflekt-m2-test\`)

| File | How | Video | Frames | Audio | Chapters | Top / bottom strip | Mode, speed |
|------|-----|-------|--------|-------|----------|--------------------|-------------|
| `t3_basic.mp4` | Premiere, YouTube scene | hevc Main10 yuv420p10le 1920×1080 60/1, bt709 tv, 25.6 Mb/s | 600 / 600 (nb_frames / counted) | aac stereo 48 k | Intro 0–5 s, Second 5–10 s | 255 25 0 / 0 16 255 | push, 44.3 fps, 13.53 s |
| `t5_51.mp4` | Premiere, 5.1 selected, **before B3 fix** | same | 600 / 600 | aac **stereo** (FL/FR −21 dB, rest −inf) | 2 | OK | push, 50.6 fps |
| `t5_51_fixed.mp4` | Premiere, 5.1, M2 5.1 test scene, stereo sequence | same | 600 / 600 | aac **6 ch 5.1**, 511 kb/s; Premiere's upmix: FL/FR/BL/BR −21 dB, FC −24 dB, LFE silent | 2 | OK | push, 50.6 fps |
| `t5_51_tones.mp4` | Premiere, 5.1, 5.1 sequence with per-channel tones | same | 600 | aac 6 ch 5.1 | 0 (no markers on that sequence) | OK | push, 50.6 fps, 11.85 s |
| `t6_ame_queue.mp4` | AME queue (sent from Premiere), library scene at CQ 23 | 18.4 Mb/s | 600 / 600 | aac stereo | 2 | OK | push, 51.2 fps, 11.72 s |
| `t6_ame_preset.mp4` | AME, preset `ReflektM2-PrDiag` (snapshot CQ 19) | 25.6 Mb/s | 600 / 600 | aac stereo | 2 | OK | push, 54.7 fps, 10.97 s |
| `ref_premiere_h264.mp4` | Premiere's own H.264, colour reference | h264 | – | – | – | – | – |

5.1 channel mapping (`t5_51_tones.mp4` against its source `source_51_tones.mov`, dominant tone per channel via a 20 Hz bandpass):

| Channel | Source | Reflekt output |
|---------|--------|----------------|
| FL | 400 Hz | 400 Hz |
| FR | 500 Hz | 500 Hz |
| FC | 300 Hz | 300 Hz |
| LFE | 60 Hz | 60 Hz |
| Ls / BL | 700 Hz | 700 Hz |
| Rs / BR | 800 Hz | 800 Hz |

Every channel lands where it was in the source, and C and LFE are not swapped. (Side channels come out labelled back L/R, as
`5.1` rather than `5.1(side)`; that is normal for AAC 5.1.)

## Other findings (not blocking)

- **F1 — Video defaults don't follow the source.** Choosing Reflekt sets the video to 720×480, 25 fps ("SD NTSC"). Only
  **Match Source** gives 1920×1080 60p. The SDK sample sets the defaults from `kExportInfo_Video*` in
  GenerateDefaultParams; Reflekt should do the same.
- **F2 — Stray/unused params.** The Video section shows "Video Codec: -1" and a "Quality 100" slider, and the Output
  summary says "Quality 100". These come from `SDKStdParams_Video` and mean nothing for Reflekt. They should be hidden.
- **F3 — Cancel is reported as an error.** After Cancel, Premiere shows a Reflekt error toast "Premiere could not render
  audio (error 1)", and the log has `ERROR [host] Reflekt: Premiere could not render audio (error 1).` right after
  `export cancelled`. The audio render call returns "suspended/aborted" on cancel. That should be treated as a cancel,
  not reported.
- **F4 — The YouTube library scene is stereo-only.** Its AAC node is fixed at `channelLayout: "stereo"`, so choosing
  5.1 in Premiere still gives a stereo file (downmixed by the core). That may be intended, but then the UI should say
  so, or the scene should follow the host's channel count. For the 5.1 test I added a fixture scene
  `%LOCALAPPDATA%\Reflekt\scenes\0d6c5e1a-51aa-4c5d-9e0f-5a2e51000001.json` ("M2 test · NVENC HEVC · AAC 5.1",
  aac 5.1 512k). Delete it when done.
- **F5 — Empty error text on begin failure.** When `rk_export_begin` fails during input validation (B2), the user sees
  "Reflekt" with no detail ("Unknown export failure" dialog, `[host] Reflekt: ` in the log). The core error isn't
  stored where `rk_export_last_error`/`rk_context_last_error` can see it.
- **F6 — String params render oddly** in Premiere 26's Export page after the first relaunch: the File Name and Summary
  boxes draw empty, and their text floats above the panel. Values still apply (Refresh and summary changes were readable,
  just mis-positioned). Typing a new File Name there did not take: outputs kept the default name and were renamed
  afterwards. This might be a Premiere UI glitch rather than Reflekt; it was not investigated.
- **F7 — Render depth:** every export logged `32f` (float BGRA). Expected for "maximum render quality"/deep colour, but
  worth checking that 8-bit sources aren't always pulled as float (speed).
- An MP4 chapter text track appears as an extra `bin_data` stream (`nb_frames=2`). Harmless, but some players list it.

## Verified vs not verified

**Verified in the real UI:**
- the Format entry and the Reflekt param section in Premiere and AME
- scene seeding, the dropdown, summary, Refresh, and the .mp4 extension
- real exports from Premiere (push mode) and AME (push mode)
- bottom-up BGRA handling (orientation correct)
- BT.709 tags and colour fidelity against Premiere's own encoder
- stereo audio
- 5.1 audio including channel mapping (after the fix)
- chapters from named sequence markers
- cancel with partial-file cleanup
- AME queue, saving a preset and reusing it, and the scene snapshot inside presets
- NVENC HEVC 10-bit encoding

**Not verified:**
- HDR / BT.2020 / PQ (section 8) and **pull mode**: all runs used push; pull is only chosen for HDR or `REFLEKT_PR_RENDER=pull`
- "Open in Reflekt Studio…" (not clicked)
- mono export; non-60 fps or interlaced sequences; long or real-footage sequences; render-queue performance at scale
- AME watch folders and PProHeadless
- running alongside Voukoder/FFmpeg-8 plug-ins **without** the PATH workaround: this fails today (B1)
- listening tests: audio was checked numerically, not by ear
- the B2/B3 fixes in the mock harness: the harness still uses float rate / enum channel values

## Re-test after fixes (2026-10-17, 04:53–05:06, normal PATH)

This used the build installed at 04:44: `Reflekt.prm` and `reflekt_core.dll`, with the FFmpeg DLLs renamed to `rk*.dll`.
Premiere (PID 8184) was started by the requesting session with the **normal PATH**, so `C:\Program Files\FFmpeg 8\*.dll`
were already loaded (the B1 condition). AME was started normally (Start menu) for this run. No code was changed.
Logs: `Adobe_Premiere_Pro-20261017-045317.log`, `Adobe_Media_Encoder-20261017-045756.log`.

| # | Check | Result | Evidence |
|---|-------|--------|----------|
| R0 | Both FFmpeg sets load side by side (B1) | **PASS** | Premiere modules: `C:\Program Files\FFmpeg 8\avcodec-62.dll` … **and** `C:\Program Files\Reflekt\bin\ffmpeg\rkutil-60.dll, rkresample-6.dll, rkscale-9.dll, rkcodec-62.dll, rkformat-62.dll, rkfilter-11.dll`. AME modules: `FFmpeg 8\avcodec-62.dll` + `Reflekt\bin\ffmpeg\rkcodec-62.dll`. Log `core ready … FFmpeg n8.1.3 … from C:\Program Files\Reflekt\bin\ffmpeg`. Voukoder Pro is listed in Format again next to Reflekt. |
| R1a | Reflekt section works, no "core not available" | **PASS** | Scene, Summary `hevc_nvenc CQ 19 10-bit · aac 320k · mp4 — ✓ ready`, Open in Reflekt Studio…, Refresh. The F6 text-field drawing glitch did not appear in this run. |
| R1b | Frame size/rate default to 1920x1080 60 without Match Source (F1) | **PASS** | Clean case: a new AME queue item (file source `source_51_tones.mov`, no Reflekt presets present) switched to Reflekt gave `1920x1080 (1.0), 60 fps` with no Match Source. Every Reflekt param creation logs `[host] video defaults from the source: 1920x1080`. In Premiere the export page auto-loaded my old preset `ReflektM2-PrDiag` (which already had 1920x1080/60), so Premiere alone doesn't prove it. |
| R1c | "Video Codec -1" and "Quality 100" gone (F2) | **PASS** | Video section shows only Frame Size / Frame Rate / Field Order / Aspect (+ More). Output summary is `Reflekt \| 1920x1080 (1.0) \| 60 fps \| Progressive \| Rec. 709 \| … \| 00:00:10:00 \| Reflekt: YouTube …`, with no "Quality 100". |
| R2 | Export with the YouTube scene: plays, 600 frames, 2 chapters, 16-bit, fps comparable | **PASS** | `r2_basic.mp4`: hevc Main10 1920x1080 60/1 bt709 tv, `nb_frames=600`, counted 600, aac stereo, chapters `Intro 0–5 s`, `Second 5–10 s`; top strip `255 25 0`, bottom `0 16 255`, green `0 217 0`, yellow `255 241 0` (identical to the 32f run). Log: `(1920x1080, 600 frames, 16-bit, hdr=none, audio stereo, 2 chapters)`, `export finished: 600 frames, 480000 audio samples in 11.24 s (push, 53.4 fps incl. Premiere rendering)` (was 44.3 fps at 32f). |
| R3 | Cancel halfway: no error toast, no partial file (F3) | **PASS** | Cancelled at 55 %. No toast or event. Log: `removed partial file …source_topred_bottomblue_1.mp4`, `export cancelled`, `[host] export cancelled by the user after 368 frames` (INFO, no ERROR). Folder has no leftover. Only a harmless `WARN [aac] 2 frames left in the queue on closing`. |
| R4 | 5.1 export with the 5.1 sequence | **PARTIAL: host side PASS, 6-channel file NOT produced in this run** | The host passes 5.1 (B3 fix holds): AME log `(1920x1080, 600 frames, 16-bit, hdr=none, audio 5.1, 0 chapters)` for the `source_51_tones` sequence and the file source. A 5.1 *scene* couldn't be selected (bug R-B1 below), so the AAC encoder stayed stereo (`open aac … stereo`) and the files are stereo downmixes (`r2_ame_queue.mp4`, `r2_ame_51.mp4`: FL 400 Hz, FR 500 Hz). 6-channel output and channel mapping were verified in the first run (`t5_51_tones.mp4`) with the same B3 code. |
| R5 | AME: send to queue and encode, AME on the normal PATH | **PASS** | Queue row Format **Reflekt**, status Done. `r2_ame_queue.mp4`: 600/600 frames, hevc Main10, orientation OK. Log `16-bit … audio 5.1`, `export finished … 11.76 s (push, 51.0 fps incl. Premiere rendering)`. A second AME item: 51.1 fps. |

### New bugs found in the re-test

- **R-B1: Scene list never picks up library changes (Premiere and AME).** I recreated the 5.1 fixture scene in
  `%LOCALAPPDATA%\Reflekt\scenes` at ~04:53, right when Premiere first loaded Reflekt. The log at 04:53:17 says
  `seeded library scene youtube-1080p60-nvenc-hevc.json`, i.e. the store looked empty at that instant. After that:
  - Premiere's Scene control stayed static text "YouTube 1080p60 · NVENC HEVC (SDR)", even after re-saving the file
    (to trigger the watcher), pressing **Refresh**, and switching Format away and back.
  - AME, launched at 04:57 after the file existed, also showed only the YouTube scene.
  - A direct `rk_store_list_json` call on the installed `reflekt_core.dll` (ctypes, same store) returns **both** scenes.
  - Editing the YouTube scene's AAC `channelLayout` to `5.1` and pressing Refresh in AME (button looks disabled), or
    creating a brand-new AME item afterwards, still encoded stereo, so the snapshot was not refreshed either. A new AME
    item seems to inherit the previous Reflekt item's params/snapshot.

  Likely causes: `scenes()` only rescans when the directory watcher sets `g_dirty`, and **Refresh doesn't force a
  rescan**. AME may also reuse last-used exporter params, including the hidden snapshot. Suggested fix: make Refresh set
  `g_dirty` and rescan, and check that the watcher is armed before the first list.
- **R-B2: Refresh / Open in Reflekt Studio… look disabled in AME's Export Settings dialog**, for an item sent from
  Premiere and for a new file item. Clicking Refresh had no visible effect. In Premiere they work.

### Re-test outputs (`C:\Users\kutay\Videos\reflekt-m2-test\`)

| File | How | Video | Frames | Audio | Chapters | Mode, speed |
|------|-----|-------|--------|-------|----------|-------------|
| `r2_basic.mp4` | Premiere, YouTube scene, stereo sequence | hevc Main10 bt709, 25.5 Mb/s, 16-bit render | 600 / 600 | aac stereo | Intro, Second | push, 53.4 fps, 11.24 s |
| `r2_ame_queue.mp4` | Premiere → AME, 5.1 sequence, YouTube scene (stereo encoder) | same | 600 / 600 | aac stereo (downmix) | 0 (no markers) | push, 51.0 fps, 11.76 s |
| `r2_ame_51.mp4` | AME file item, 5.1 requested (scene snapshot still stereo) | same | 600 | aac stereo (downmix) | 0 | push, 51.1 fps, 11.74 s |

Cleanup: the 5.1 fixture scene was deleted, the YouTube scene is back to its original content (`cq 19`, stereo), and my
two test presets (`ReflektM2-PrDiag.epr`, `ReflektM2-51.epr`) were moved aside during the F1 check and then restored.
Premiere and AME are left running (normal PATH).

## Re-test 2: R-B1 scene-list refresh (2026-10-17, 05:12–05:14, normal PATH)

Build: `Reflekt.prm` from 05:10 (the 2 s staleness rescan, plus a forced rescan on Refresh, is in `plugin/src/host.cpp` `scenes()`).
Premiere and AME were both launched from the Start menu. Logs: `Adobe_Premiere_Pro-20261017-051210.log`, `Adobe_Media_Encoder-20261017-051336.log`.

| # | Check | Result | Evidence |
|---|-------|--------|----------|
| 1a | Fixture scene created while Premiere's Export page is open shows up after Refresh | **FAIL** | Reflekt loaded in Premiere at 05:12:11. The 5.1 fixture `0d6c5e1a-51aa-4c5d-9e0f-5a2e51000001.json` was written at 05:12:20. Refresh at ~05:12:23 logged `scene selected: YouTube 1080p60 · NVENC HEVC (SDR) rev 1`, but the Scene control stayed static text "YouTube 1080p60 · NVENC HEVC (SDR)" (no dropdown; clicking it does nothing). |
| 1b | …or after re-opening the Format | **FAIL** | Format H.264 → Reflekt (new params, log `05:12:43 video defaults from the source: 1920x1080`): still only the YouTube scene. |
| 1c | Export source_51_tones with the fixture → 6-ch 5.1, tones as in run 1 | **NOT RUN** | Blocked by 1a/1b: the scene can't be selected. 6-channel output and the per-channel mapping (FL 400, FR 500, FC 300, LFE 60, BL 700, BR 800 Hz) remain verified only from the first run (`t5_51_tones.mp4`). |
| 2 | New AME Reflekt item lists the scene without Refresh (fixture saved ~75 s before AME started) | **FAIL** | AME started 05:13:36. New file item `source_51_tones.mov` → Format Reflekt (AME auto-applied my preset `ReflektM2-51`, Channels 5.1). The Reflekt tab Scene is static "YouTube 1080p60 · NVENC HEVC (SDR)" only. Refresh and Open in Reflekt Studio… are still drawn disabled in AME (R-B2). |
| 3 | Cleanup | Done | Fixture scene deleted (`scenes\` has only `6f1c2b0e-….json`, cq 19, stereo). AME and Premiere quit via their close buttons (no prompts). |

Notes for the fix:
- The store itself is fine. In the previous re-test, `rk_store_list_json` on the installed core returned both scenes.
  The two dropdown values differ (`scene_value`: YouTube 503971644, fixture 738624400), so it isn't a value collision.
- `scenes()` now rescans (2 s staleness / forced), yet both hosts show a single **static** entry. Either the constrained
  list built in `sync_ui` never reaches the host UI (e.g. `post_process_params`/`sync_ui` isn't called on these paths,
  or Premiere/AME ignore constrained-value changes after the param was first shown), or `scenes()` returns one entry
  in-process. Log the entry count in `sync_ui` / `generate_default_params` to tell which. In the very first run (02:38)
  a dropdown with both scenes did appear, after a full restart *with the fixture already present*. That suggests the
  constrained list is only taken when it is built at host start / first param creation.
- No new 5.1 or audio output was produced in this run, so there is nothing new to ffprobe.

## Diagnostic run: scene list (R-B1), 2026-10-17 05:18–05:24

Diagnostic build (logs `scene store rescanned`, `scene dropdown rebuilt`, `selector …`). Premiere launched from the Start
menu. AME not run. Log: `Adobe_Premiere_Pro-20261017-051923.log` (plus `…-052158.log` for the LF repeat).

**Fixture:** written at 05:18:13, before launching anything, by Python from my agent shell:
`json.dump(scene, open(path, 'w', encoding='utf-8'), ensure_ascii=False, indent=2)`, i.e. UTF-8 **without BOM**,
CRLF line endings (Windows text mode). First 200 bytes (`Format-Hex`):

```
7B 0D 0A 20 20 22 73 63 68 65 6D 61 56 65 72 73  {..  "schemaVers
69 6F 6E 22 3A 20 31 2C 0D 0A 20 20 22 69 64 22  ion": 1,..  "id"
3A 20 22 30 64 36 63 35 65 31 61 2D 35 31 61 61  : "0d6c5e1a-51aa
2D 34 63 35 64 2D 39 65 30 66 2D 35 61 32 65 35  -4c5d-9e0f-5a2e5
31 30 30 30 30 30 31 22 2C 0D 0A 20 20 22 6E 61  1000001",..  "na
6D 65 22 3A 20 22 4D 32 20 74 65 73 74 20 C2 B7  me": "M2 test ·
20 4E 56 45 4E 43 20 48 45 56 43 20 C2 B7 20 41   NVENC HEVC · A
41 43 20 35 2E 31 22 2C 0D 0A 20 20 22 64 65 73  AC 5.1",..  "des
63 72 69 70 74 69 6F 6E 22 3A 20 22 54 65 73 74  cription": "Test
20 66 69 78 74 75 72 65 20 66 6F 72 20 74 68 65   fixture for the
20 4D 32 20 35 2E 31 20 63 68 65 63 6B 2E 22 2C   M2 5.1 check.",
0D 0A 20 20 22 74 61 67 73 22 3A 20 5B 0D 0A 20  ..  "tags": [..
20 20 20 22 79 6F 75 74                              "yout
```

**UI at each step:**
1. Export page → Format Reflekt: Scene is **static text with 1 entry**, "YouTube 1080p60 · NVENC HEVC (SDR)" (not a
   dropdown; clicking does nothing). Preset auto-loaded `ReflektM2-PrDiag`.
2. Refresh: unchanged, 1 static entry.
3. Format H.264 → Reflekt: unchanged, 1 static entry.
4. Premiere quit normally.

**Log lines (rescanned / dropdown / selector), in order:**
```
05:19:24.507 [host] selector BeginInstance -> 0
05:19:24.508 [host] scene store rescanned: 1 scene(s): YouTube 1080p60 · NVENC HEVC (SDR) (rev 1)
05:19:24.508 [host] selector GenerateDefaultParams -> 0
05:19:24.695 [host] scene dropdown rebuilt: 1 scene(s), selected value 503971644 ('YouTube 1080p60 · NVENC HEVC (SDR)' in snapshot)
05:19:24.696 [host] selector PostProcessParams -> 0
05:19:24.710 [host] scene dropdown rebuilt: 1 scene(s), selected value 503971644 (… in snapshot)
05:19:24.710 [host] selector PostProcessParams -> 0
05:19:24.712 [host] scene dropdown rebuilt: 1 scene(s), selected value 503971644 (… in snapshot)
05:19:24.712 [host] selector PostProcessParams -> 0
05:19:24.734 [host] scene dropdown rebuilt: 1 scene(s), selected value 503971644 (… in snapshot)
05:19:24.734 [host] selector PostProcessParams -> 0
05:19:24.735 [host] scene dropdown rebuilt: 1 scene(s), selected value 503971644 (… in snapshot)
05:19:24.735 [host] selector PostProcessParams -> 0
05:19:37.160 [host] scene store rescanned: 1 scene(s): YouTube 1080p60 · NVENC HEVC (SDR) (rev 1)
05:19:37.161 [host] scene dropdown rebuilt: 1 scene(s), selected value 503971644 (… in snapshot)
05:19:37.161 [host] selector ParamButton -> 0
05:19:43.262 [host] selector EndInstance -> 0
05:19:48.844 [host] selector BeginInstance -> 0
05:19:48.844 [host] scene store rescanned: 1 scene(s): YouTube 1080p60 · NVENC HEVC (SDR) (rev 1)
05:19:48.845 [host] selector GenerateDefaultParams -> 0
05:19:48.846 [host] scene dropdown rebuilt: 1 scene(s), selected value 503971644 (… in snapshot)
05:19:48.846 [host] selector PostProcessParams -> 0
05:19:48.858 [host] scene dropdown rebuilt: 1 scene(s), … 05:19:48.880 (×4 more PostProcessParams, all 1 scene)
```
The plug-in's UI path works: every PostProcessParams and ParamButton rebuilds the dropdown from a fresh rescan. The
**store rescan itself returns 1 scene**.

**Root cause: not a Reflekt bug, a test-environment artifact.** The Claude desktop app is an MSIX-packaged app.
File writes under `%LOCALAPPDATA%` made by processes it starts (my Bash, PowerShell and Python) are **redirected** to
`C:\Users\kutay\AppData\Local\Packages\Claude_pzs8sxrjxfjjc\LocalCache\Local\Reflekt\…`. Those processes see a merged
view, so the fixture *looked* present in `%LOCALAPPDATA%\Reflekt\scenes`, and my ctypes `rk_store_list_json` call (also a
child of the app) listed both scenes. Premiere started from the Start menu sees only the real folder, where the fixture
never existed. Evidence:
- `Get-ChildItem …\Packages\Claude_pzs8sxrjxfjjc\LocalCache\Local\Reflekt\scenes` shows `0d6c5e1a-….json` (05:20:56) and my
  05:06 copy of the YouTube scene.
- That LocalCache `logs\` folder holds only the logs of runs where Premiere/AME were **launched from my shell**
  (02:13–02:44), i.e. those hosts were inside the redirection too.
- Ruled out by experiment: BOM (none), encoding (valid UTF-8, `·` = `C2 B7`), ACLs (identical to the YouTube scene),
  CRLF (re-ran with the file converted to LF at 05:20:57: `05:21:58 scene store rescanned: 1 scene(s)`), and
  dropdown-value collision (503971644 vs 738624400).

**Consequences for the earlier results:**
- **R-B1 (Re-test) and Re-test 2 items 1–2 are invalid as product bugs.** The fixture was never in the store Premiere/AME
  read. The 05:10 "rescan on Refresh / when stale" change was not actually exercised by a real new scene.
- In the **first run**, Premiere/AME were launched from my shell (to remove FFmpeg from PATH), so they shared the
  redirected view. That's why the fixture and the CQ 19→23 edit were visible then. Those results (sections 6.4, 7, 5.1)
  remain valid for *that* setup.
- My scene edits/restores (05:06 copy) live only in LocalCache. The real
  `%LOCALAPPDATA%\Reflekt\scenes\6f1c2b0e-….json` is the one the plug-in seeded/kept, and Premiere reports it as rev 1.
- To test library changes against a normally launched Premiere/AME, the scene file must be written by a process
  **outside** the Claude package: e.g. Notepad/Explorer opened by the user, Reflekt Studio, or a terminal not started
  by the Claude app. A process the Claude app spawns can't do it.

Cleanup: fixture deleted (from the redirected folder, the only place it existed). Premiere quit normally. AME not
started.

## M2 leftovers closed (2026-10-18, see M3-hand-test-results.md §C/§D)

| Item | Result | Evidence |
|------|--------|----------|
| 8 HDR (real Rec. 2100 PQ sequence, 100-nit white matte, "YouTube 4K60 HDR10 (PQ) · NVENC HEVC") | **PASS** | `hevc Main10 3840x2160 bt2020nc/smpte2084/bt2020` + mastering display + CLL 1000/400; Y = 511 (≈ 102 nits; 100 nits = 509), U = V = 512; pull (colour-managed), 18.6 fps |
| Mono (x264 + AAC scene with channels = same as sequence, stereo source L 440 / R 660 Hz) | **PASS** | `aac channels=1 mono`; 440 Hz and 660 Hz bands both −27.1 dB; push, 76.2 fps. Note: all library AAC scenes fix stereo, so Mono with them still gives 2 channels |
