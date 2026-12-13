# M2 — Premiere Pro / Media Encoder exporter: report (2026-10-17)

## What was built
| Piece | Where |
|---|---|
| `Reflekt.prm`: entry point, selector dispatch, exceptions never reach the host | [plugin/src/plugin_main.cpp](../plugin/src/plugin_main.cpp) |
| Export settings UI (details below) | [plugin/src/params.cpp](../plugin/src/params.cpp) |
| Export (details below) | [plugin/src/render.cpp](../plugin/src/render.cpp) |
| Runtime core loader, scene list from the shared store, store-folder watcher, first-run library seeding, SDK suite handling | [plugin/src/host.cpp](../plugin/src/host.cpp) |
| Header-only `reflekt_core` loader for any host (full-path `LoadLibraryExW` + `GetProcAddress`) | [include/reflekt/reflekt_loader.h](../include/reflekt/reflekt_loader.h) |
| Core additions: `rk_scene_host_hints_json` (what a scene needs from the host, shared by every host) and `rk_context_log` | core |
| Mock Premiere host that loads the real `.prm` and drives every selector | [tests/prm_host/](../tests/prm_host) |
| Dev installer / uninstaller (one UAC prompt) | [scripts/install-dev.ps1](../scripts/install-dev.ps1) |
| Manual test checklist | [docs/M2-test-checklist.md](M2-test-checklist.md) |

**Export settings UI:**
- Premiere's own standard params via the Std Param Suite: frame size, frame rate, field order, PAR, max depth, sample rate, channels.
- A Reflekt section: Scene dropdown, read-only summary with validation status, Open in Reflekt Studio, Refresh.
- A hidden scene snapshot saved with presets and AME queue items.
- File extension taken from the scene.
- Colour-space answer: BT.709 RGB, or BT.2100 PQ/HLG RGB for HDR scenes.

**Export:**
- Push loop (`DoMultiPassExportLoop`, including repeated frames).
- Colour-managed pull renderer (`RenderColorManagedVideoFrame2` with `exportColorSpaceID` and the LUT) for HDR. It is also the fallback when the push loop is refused.
- Audio from the channel-labelled renderer in FFmpeg's 5.1 order.
- Audio-only exports.
- Markers become chapters.
- Cancel, progress, and errors shown through the Error Suite and AME events.

## What was compiled and run (measured)
- **Build:** `Reflekt.prm` builds with 0 warnings and the `/MD` runtime, as Adobe asks. It exports only `xSDKExport` and imports only Windows and CRT DLLs; core and FFmpeg are loaded at runtime from `C:\Program Files\Reflekt\bin`.
- **Mock-host harness** (`tests\prm_host\run.ps1`): every check passes in 6 scenarios. Each loads the real `.prm`, runs Startup → BeginInstance → GenerateDefaultParams → PostProcessParams → scene pick → Summary → Extension → OutputSettings → Validate → ColourSpace → Export2 → EndInstance → Shutdown, and checks the output with ffprobe/ffmpeg:
  1. **push loop** → 60 H.264 frames (one delivered as a repeat), AAC stereo, 2 chapters "Intro"/"Second", picture the right way up (top pixel 255,1,0)
  2. **colour-managed pull loop**, 32-bit float frames → 30 frames
  3. **HDR10 scene** → requested "BT.2100 PQ RGB"; HEVC 10-bit tagged BT.2020/PQ
  4. **5.1** → 5.1 layout
  5. **audio only** → FLAC only, no video stream
  6. **cancel at frame 40** → host gets Abort and the partial file is deleted
- **Core tests:** still 42/42 after the core additions.
- **Install** (with your UAC approval): plug-in, core, FFmpeg and library copied.
- **Real Premiere Pro 26.5.2:** loaded and recognised `Reflekt.prm` ("This plugin was recognized by loader …", per `Plugin Loading.log`).
- **Real Media Encoder 26.5.2:** loaded and recognised `Reflekt.prm` (same log entry).

## Not verified yet — needs the checklist run inside Premiere/AME
- **Export page:** Reflekt appears in the Format list, and the Reflekt section and summary render as intended.
- **Real exports:** a real export from Premiere and from the AME queue, and presets keeping the scene snapshot.
- **Row order:** whether Premiere's BGRA frames are bottom-up (the plug-in assumes so; `REFLEKT_PR_TOPDOWN=1` flips it). The harness only proves the plug-in handles the order it assumes.
- **Real HDR:** that "BT.2100 PQ RGB" with 32-bit float frames really gives PQ-encoded values.
- **Mono:** that the mono label (`Discrete`) gives a proper downmix.
- **Speed:** real throughput inside Premiere (the log prints fps per export).

## Problems found and decided during M2
- **Colour management:** the push loop has no colour-space input, so HDR goes through the colour-managed pull renderer. This decision came from reading the SDK headers.
- **Registry:** writing `HKLM\SOFTWARE\Reflekt` is blocked on this PC even when elevated (probably security software). The installer treats that step as optional, and the plug-in falls back to `%ProgramFiles%\Reflekt\bin`. I did not try to work around the block.
- **Screen control:** computer use isn't enabled in this session, so I couldn't drive Premiere's UI myself.

## Known limitations
- **Audio tracks:** Premiere hands the exporter the sequence mix only. Scene inputs that ask for a specific host track get no stream (logged). Per-track or stem export needs the multichannel-master approach (later). *Done in December 2026: see [multitrack-audio.md](multitrack-audio.md).*
- **Chapter markers only:** "chapter-markers-only" currently behaves like "all markers".
- **Open in Reflekt Studio:** opens the scene JSON in Notepad until Studio exists (M3).
- **DLL clashes:** unchanged since M1. Another plug-in that already loaded `avutil-60.dll` could still capture our FFmpeg's internal imports. A renamed FFmpeg build is the long-term fix.

## Update — fixes after the first real-Premiere test (2026-10-17)
| Issue (see M2-test-results.md) | Fix | Verified here |
|---|---|---|
| **B1: DLL clash** with another FFmpeg 8 in the process | FFmpeg DLLs get private names of the same length (`rkutil-60.dll`, `rkcodec-62.dll`, …), with import/export name strings patched ([scripts/rename-ffmpeg.ps1](../scripts/rename-ffmpeg.ps1), run by CMake). Import libraries are bound to those names. The core's delay-load hook binds by library role. A standard user-supplied build is still accepted. | `reflekt-clash-test` loads `C:\Program Files\FFmpeg 8` first, then encodes 30/30 frames through the core with both FFmpegs loaded (PASS). `dumpbin`: the `rk*` DLLs import only `rk*` names. |
| B2 / B3: int sample rate; channel count 6 for 5.1 | The test session fixed both in `render.cpp` | The mock host now stores the params the way Premiere 26 does; harness passes |
| F1: video defaults 720×480 / 25 fps | After AddStandardParams, width/height/fps/PAR/field are set from `kExportInfo_*` (skipped for AME's 0×0 dummy source) | Harness check "video defaults follow the source" PASS |
| F2: "Video Codec −1", "Quality 100" | `ADBEVideoCodec` and `ADBEVideoQuality` are hidden at creation and in PostProcessParams (covers older presets) | Harness check PASS |
| F3: error toast on cancel | `GetAudio` returning Abort is treated as a user cancel | Harness: the mock returns Abort from audio after Cancel, and no error is reported (PASS) |
| F5: empty error text | Core `rk_export_begin` input errors now set `rk_context_last_error`; the plug-in falls back to a pointer to the log | New core test PASS |
| F7: always 32-bit float | Depth comes from the scene: 8u for 8-bit, **16u** for SDR >8-bit, 32f for HDR. 16u is retried as 32f if Premiere refuses it. "Use Maximum Render Quality" no longer forces depth. A frame-format sanity check was added. | Harness: 8u / 16u / 32f per scenario, 16-bit frames decode the right way up with correct colour |

Totals: 43/43 core tests, the clash test and all harness scenarios pass; the build has 0 warnings. The fixed build is installed (04:44).
**Pending:** re-test in real Premiere/AME with the normal PATH (the other FFmpeg 8 is confirmed loaded inside Premiere next to `Reflekt.prm`).

### Scene-list bug (R-B1): not a product bug
The diagnostic build's logs show the plug-in rebuilding the Scene dropdown on every PostProcessParams and Refresh call, from a fresh rescan of the scene library. The rescan found 1 scene because the test scene was never in the real folder. The Claude desktop app is MSIX-packaged: files that processes it starts write under `%LOCALAPPDATA%` are redirected to `%LOCALAPPDATA%\Packages\Claude_*\LocalCache\Local\…`, and those same processes see a merged view. A normally launched Premiere/AME only sees the real folder. The earlier "pass" in run 1 happened because Premiere was launched *from* the agent shell, so it shared the redirected view.
**Testing note:** scene files used to test a normally launched Premiere/AME must be written by a process outside the Claude app (Notepad, Explorer, Reflekt Studio, a terminal the user opens). The rescan-on-Refresh/staleness change stays in, since it's cheap and covered by the harness.
