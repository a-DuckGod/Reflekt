# Reflekt — M0 Plan

Status: **draft for approval**. Nothing in this milestone is compiled product code; it is design, contracts and a measured environment survey. Section 9 lists the decisions I need from you before M1.

---

## 0. Environment survey (measured on your machine, 2026-10-17)

| Item | Found | Consequence |
|---|---|---|
| GPU | RTX 3080 Ti, driver 617.42, 12 GB | NVENC H.264/HEVC available |
| `h264_nvenc` live test (10 frames 720p → null) | **OK** | |
| `hevc_nvenc` live test | **OK** | |
| `av1_nvenc` live test | **Fails** ("no packets") although the encoder is *compiled in* | Confirms runtime probing is mandatory: "listed by FFmpeg" ≠ "usable on this GPU" |
| Premiere Pro | **26.3.2** at `C:\Program Files\Adobe\Adobe Premiere Pro 2026` | Target SDK 26.x |
| Adobe Media Encoder | **Not installed** | AME loading can't be tested until you install AME 2026 |
| MediaCore folder | contains `VoukoderPro.prm`, `VoukoderPro.aex`, Autokroma Influx | Must coexist with Voukoder's own FFmpeg DLLs → strict DLL isolation (R3) |
| Compiler | VS Build Tools 2022, MSVC 14.44, bundled CMake + Ninja (not on PATH) | Enough for C++20 core + plug-in |
| FFmpeg | 8.1.1 gyan "full_build" — **static exe, GPL, no DLLs / headers** | Useful as a reference tool only; we need a *shared + dev* build (section 6) |
| Premiere Pro C++ SDK | Not found | You download it from Adobe Developer Console; it is not redistributable, so it is never committed to the repo |
| Qt | Not installed | Needed for M3 if Qt is chosen |

Not yet probed: Intel QSV on the i7-8700K iGPU (usually disabled in BIOS when a dGPU is present — will be detected at runtime anyway).

---

## 1. Architecture

```mermaid
flowchart LR
  subgraph Hosts
    PR["Premiere Pro / AME<br/>Reflekt.prm"]
    ST["Reflekt Studio<br/>(editor + Scene Test)"]
    TC["Reflekt Transcode<br/>(batch / watch folder)"]
    FUT["Future hosts<br/>AE · Resolve · VEGAS"]
  end
  subgraph Core["reflekt_core.dll  — stable C ABI (reflekt.h)"]
    API["C ABI facade"]
    SC["Scene model<br/>load · validate · migrate"]
    EX["Graph executor<br/>threads + bounded queues"]
    CAP["Capability probe<br/>encoders · filters · HW"]
    LOG["Logger<br/>phases · retention"]
    STORE["Preset store<br/>atomic writes · watcher"]
  end
  subgraph FF["FFmpeg shared libs (major 62 ABI)<br/>bundled LGPL build OR user GPL build"]
    AVF[libavfilter] --- AVC[libavcodec] --- AVFMT[libavformat] --- SWS[libswscale / libswresample]
  end
  PR -->|frames + audio + markers + colour| API
  TC -->|demuxed frames| API
  ST -->|synthetic frames| API
  FUT -.-> API
  API --> SC --> EX --> FF
  API --> CAP --> FF
  STORE <--> FS[("%LOCALAPPDATA%\\Reflekt")]
  PR <-->|read| STORE
  ST <-->|read/write| STORE
  TC <-->|read| STORE
  PR -->|"Open editor" button: launch with --scene id| ST
```

### Data path inside one export

```
Host frame (BGRA/VUYA/YUV420 planar, 8/16/32f)
  └─ InputNode: wraps as AVFrame (zero-copy when stride/format allow), tags range/primaries/trc/matrix, PTS
       └─ FilterChain (libavfilter graph per input chain; auto-inserted format conversion at the end)
            └─ EncoderNode (one AVCodecContext; HW frames context for NVENC when beneficial)
                 └─ packets fan out ─┬─ MuxerNode A → OutputNode File
                                     └─ MuxerNode B → OutputNode SRT/RTMP   (parallel outputs)
  after successful CLOSE → PostProcessNode (command with tokens)
```

Threading: host thread pushes into a bounded queue per input (back-pressure, fixed memory). One worker per filter+encoder chain, one per muxer. Cancellation is an atomic flag checked at every queue boundary; `rk_export_cancel()` returns immediately and the export unwinds with partial-file cleanup.

---

## 2. Components and boundaries

| Component | Language / stack | Depends on | Boundary |
|---|---|---|---|
| `reflekt_core.dll` | C++20, CMake | FFmpeg (dynamic), nlohmann/json, fmt | **C ABI only** (`include/reflekt/reflekt.h`): opaque handles, POD structs with `struct_size` for versioning, UTF-8 strings, no C++ types/exceptions across the boundary |
| `Reflekt.prm` | C++20 + Premiere SDK | core via `LoadLibraryExW` with full path | Talks to Premiere only through SDK suites; talks to core only through `reflekt.h` |
| Reflekt Studio | see decision D1 | core | Same C ABI + reads/writes the store |
| Reflekt Transcode | same stack as Studio + CLI | core | Same C ABI; demux via core helper |
| `reflekt-cli` (M1) | C++20 | core | Test harness, synthetic sources, used in CI |

Product name lives in one place: [`cmake/Product.cmake`](../cmake/Product.cmake) → generated `product_config.h` + Windows version resources + installer variables. Studio/Transcode strings derive from it.

### Why a C ABI
Premiere, AE, Resolve (OFX/IOPlugin), VEGAS (FileIO) all load plug-ins built with different MSVC runtimes/settings. A C ABI with opaque handles lets one core DLL serve all of them and be updated independently.

---

## 3. Premiere Pro / AME exporter plug-in

### What is certain from the SDK model
- Exporter = DLL renamed `.prm`, entry point `xSDKExport(selector, stdParms, param1, param2)`.
- Selectors used: `exSelStartup` (register "Reflekt" format, class ID, file-type, `canEmbedCaptions`, audio/video support), `exSelBeginInstance`/`EndInstance`, `exSelGenerateDefaultParams`, `exSelPostProcessParams` (labels, dropdown contents), `exSelValidateParamChanged`, `exSelGetParamSummary` (the native summary text = our scene summary), `exSelParamButton` (our **"Open in Reflekt Studio…"** button), `exSelQueryExportFileExtension` (extension follows the scene's muxer), `exSelQueryOutputSettings`, `exSelExport`.
- Export Param Suite param types we use: dropdown (constrained int list) for Scene, string (read-only) for summary, button, plus the standard `ADBEVideoWidth/Height/FPS/FieldType/Aspect`, `ADBEAudioRatePerSecond/NumChannels`, Match Source, Max Depth, Max Render Quality.
- Push model via **Exporter Utility Suite** `DoMultiPassExportLoop` (Premiere drives rendering and calls us per frame — fastest path, render is parallelised by Premiere). Pull fallback via Sequence Render Suite. Audio via Sequence Audio Suite (float planar).
- Cancel: returning `exportReturn_Abort` from the frame callback / checking the progress suite; progress is reported by Premiere in push mode and by us during audio-only.
- Output: Premiere hands us the final path; we write there directly (no temp-and-copy).

### Scene binding (important design choice — part of D2)
The dropdown stores the **scene id**, and a hidden param stores a **snapshot of the scene JSON** at the moment the export settings were committed. Export uses the snapshot, so an AME queue item or saved `.epr` preset renders exactly what you queued even if the scene is later edited. If the store's revision is newer, the summary shows "Scene changed since queued — click to refresh". (Alternative: always use the live scene; simpler but non-deterministic.)

### Checked against the Premiere Pro 26.0 SDK headers (2026-10-17)
Read from the headers in `third_party/premiere-sdk-26.0`. Nothing here has been run inside Premiere yet.
1. **Colour / HDR handoff — supported.** The `exSelQueryExportColorSpace` selector has the exporter fill a `ColorSpaceRec` (type `kPrSDKColorSpaceType_Predefined`, names in `PrSDKColorSpaces.h`: `"BT.709"`, `"BT.2100 PQ"`, `"BT.2100 HLG"`, …). **We tell Premiere which colour space to render in**, based on the scene. `exExporterInfoRec.supportsColorManagement` must be set. `exSelExport2` / `exDoExportRec2` also passes `exportColorSpaceID` and an `exportLUTID`.
2. **Markers → chapters — supported.** `PrSDKMarkerSuite.h` has `GetFirstMarker`/`GetNextMarker`, name, start time and duration, plus a `MarkerType` (timeline vs DVD). How it binds to the exporter's `timelineData` gets confirmed in M2.
3. **Pixel formats.** Premiere can hand us the encoder's format directly, so most colour conversion stays inside Premiere's renderer (good for R5):
   - `..._BIPLANAR_10u_as16u_709` = P010, Rec.709
   - `..._2020_HDR` = P010, PQ
   - `..._2020_HDR_HLG` = P010, HLG
   - NV12, YV12 (709 / 601, plus full-range variants), V210, BGRA 8u/16u/32f, VUYA 8u/16u/32f
4. **Resources: no PiPL needed on Windows.** The 26.0 sample exporter's `.rc` is literally empty. The exporter is found by its `xSDKExport` entry point; set `interfaceVersion = EXPORTMOD_VERSION` (`prExportVersion800`). 26.0 also adds Windows ARM sample projects, which makes the ARM64 port easier.
5. **5.1 order:** Premiere's channel order differs from FFmpeg's. The plug-in reorders channels before handing them to the core (M2). The core only relabels `5.1` ↔ `5.1(side)`.
6. **Feature to use later:** `exDoExportRec2.maximumFileSize` (AME "target file size") could feed our 2-pass target-size mode.

### Install location and why
`C:\Program Files\Adobe\Common\Plug-ins\7.0\MediaCore\Reflekt\Reflekt.prm`
The **MediaCore** folder is the shared plug-in folder scanned by Premiere Pro, Media Encoder, After Effects (for its Premiere-format plug-ins) and Audition; installing into a version-specific Premiere folder would hide the exporter from AME. The installer reads the path from the registry (`HKLM\SOFTWARE\Adobe\Premiere Pro\CurrentVersion\Plug-InsDir`) instead of hard-coding it.
`reflekt_core.dll` and FFmpeg DLLs live in `C:\Program Files\Reflekt\` — **not** in MediaCore — so they never collide with `VoukoderPro.prm`'s FFmpeg DLLs. The `.prm` loads the core by absolute path with `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR`.
Rescan: hold **Shift** while launching Premiere; check `%APPDATA%\Adobe\Premiere Pro\26.0\Plugin Loading.log`.

### SDK UI limits (being explicit)
Premiere's Export page renders exporter params itself. An exporter **cannot** draw custom UI there (no node graph, no custom controls, no styling). What fits: native params, the Scene dropdown, a summary string, and buttons. The rich UI therefore lives in Reflekt Studio, opened by the button with `--scene <id>`, and the dropdown refreshes from the store watcher. A UXP panel could add a dockable "Reflekt" panel inside Premiere later (scene picker + quick toggles), but it still couldn't change the Export page itself — I'd treat that as optional M4+.

---

## 4. Preset store and schema

- Location: `%LOCALAPPDATA%\Reflekt\` → `scenes\<uuid>.json`, `history\<uuid>\<rev>.json` (versioning + diff), `settings.json`, `logs\`, `backups\`.
- Built-in library ships read-only in `C:\Program Files\Reflekt\library\`; "Use" copies it into the store.
- Writes are atomic (temp file + `ReplaceFileW`); every save bumps `revision`. Watchers: `ReadDirectoryChangesW` in the plug-in, `QFileSystemWatcher` (or equivalent) in Studio, debounced 150 ms.
- Schema: [`schema/reflekt-scene.schema.json`](../schema/reflekt-scene.schema.json) (JSON Schema 2020-12), example: [`library/youtube-1080p60-nvenc-hevc.json`](../library/youtube-1080p60-nvenc-hevc.json).
- **Graph is the single source of truth.** The optional `quick` block records the Quick-mode intent that generated it. Editing in Advanced marks the quick block `detached`; Quick mode then shows "Custom (edited in Advanced)" with a one-click re-sync. Nothing is ever discarded on a mode switch.
- AVOptions are stored as **strings** (exactly what `av_opt_set` receives) — lossless, and the typed form is rebuilt from runtime introspection, so a newer FFmpeg with extra options needs no schema change.

### Versioning and migration plan
- `schemaVersion` (integer) on every file. Core holds a chain of pure migrations `v1→v2→…`; load = parse → migrate in memory → validate.
- First write after a migration copies the original to `backups\` once.
- A file with a **newer** `schemaVersion` than the running core opens **read-only** with a banner; never silently downgraded.
- Unknown fields are preserved on round-trip (`x-` prefix reserved for extensions).

---

## 5. Engine (M1 scope)

- Capability probe: iterate `av_codec_iterate`/`avfilter` registries, then **live-open** each HW encoder with a tiny frame (as measured above for AV1) and cache results per driver version.
- Filters exposed: single-input/single-output, same media type, not hwaccel-only; typed forms from `AVOption` tables; raw-options field passes `key=value:…`.
- Validation engine (one rule set used by Studio, plug-in and CLI): encoder↔muxer compatibility via `avformat_query_codec`, pixel-format/bit-depth vs encoder support, HDR side data vs codec, alpha vs codec/container, stream count ≥ 10. Each rule yields `{severity, nodeId, code, message, overridable}`.
- Phased logging (`PRE-INIT, INIT, PRE-OPEN, OPEN, ENCODE, PRE-CLOSE, CLOSE`), retention, system header (OS, GPU, driver, FFmpeg build config/licence).
- Determinism for "per-host parity": the executor gets identical frames + identical scene ⇒ identical packets for deterministic encoders (CPU encoders with fixed threads). A golden-hash test in CI verifies the CLI path; Premiere parity is measured in M5.

---

## 6. Licensing

| Build | Contains | Can we ship it? |
|---|---|---|
| **LGPL shared** (no `--enable-gpl`, no `--enable-nonfree`) | NVENC/AMF/QSV, SVT-AV1, libaom, rav1e, libvpx, ProRes (prores_ks/aw), DNxHR, FFV1, CineForm, UT Video, PNG/WebP/GIF, AAC (native), Opus, Vorbis, FLAC, ALAC, MP3 (LAME is LGPL), AC-3/E-AC-3, TrueHD, DTS (experimental), PCM | Yes, with LGPL notices, source offer, and user-replaceable DLLs (we satisfy this by dynamic linking) |
| **User GPL build** | + libx264, libx265, xvid, vidstab… | We don't ship it; Settings → "FFmpeg folder" lets the user point at their own shared build of the **same major ABI** (avcodec 62). Core verifies versions/licence string at load and shows which encoders it unlocked |
| `libfdk_aac` | needs `--enable-nonfree` | Never distributable by anyone; only usable if the user builds it themselves |

Implication for **our own** code: if Reflekt is closed source, it must only *load* GPL FFmpeg at the user's request, never ship it. If Reflekt is GPL-3 open source, we could ship a GPL build ourselves. → decision D3.

Qt (if chosen) is LGPLv3 when dynamically linked — compatible with either model. The Premiere SDK is used under Adobe's SDK licence and never redistributed; developers download it themselves (`-DREFLEKT_PREMIERE_SDK=<path>`).

---

## 7. Risk list

| # | Risk | Impact | Likelihood | Mitigation |
|---|---|---|---|---|
| R1 | Export page cannot host custom UI | UX | Certain | Dropdown + summary + button + Studio; optional UXP panel later |
| R2 | AME doesn't load / list the exporter (resource/version mismatch) | Blocker for queueing | Medium | Mirror SDK 26 sample resources exactly; test in AME (needs AME installed); log every selector call at debug level |
| R3 | DLL collisions with Voukoder Pro / other plug-ins shipping FFmpeg | Crash on load | **Observed in M1**: `C:\Program Files\FFmpeg 8` on PATH got into the process; fixed for the core's own imports, see M1 report | Core + FFmpeg outside MediaCore, loaded by absolute path; optional renamed FFmpeg DLL suffix (`--build-suffix=-rk`) for the bundled build |
| R4 | Colour/HDR metadata not exposed to exporters in 26.x | Wrong tags on HDR exports | Medium | Verify in SDK; fall back to scene-declared colour with visible warning; ffprobe-based checks in tests |
| R5 | Pixel-format conversion cost (BGRA 32f → yuv420p10 on CPU) dominates at 4K | Slower than Premiere's own export | High for 10-bit | Request native YUV formats where possible; zimg/swscale with threads; for NVENC, upload and convert on GPU (`hwupload_cuda` + `scale_cuda`) — benchmarked in M5 |
| R6 | Push-loop frame ordering / threading semantics differ from assumptions | Glitches | Low-Med | Reorder buffer keyed by PTS; stress test with 3-frame and 10k-frame exports |
| R7 | AV1/other HW encoders listed but unusable (seen today) | Failed exports | Certain | Live probe + cache; UI greys out with reason |
| R8 | FFmpeg ABI drift if user points to another major | Crash | Medium | Check `avcodec_version()` major and `avutil` config before loading anything else |
| R9 | 5.1 channel order mismatch | Swapped surrounds | Medium | Explicit layout map + a 6-tone test file in Scene Test |
| R10 | Mica/acrylic + QML blur performance on large graphs | UI jank | Low-Med | Only the window backdrop uses system Mica; panels use solid translucent fills, no stacked blurs (matches your spec) |
| R11 | Store edited concurrently by Studio and plug-in | Lost writes | Low | Atomic replace + revision check (optimistic concurrency) |
| R12 | Premiere plug-in cache hides a rebuilt plug-in | Dev friction | High | Shift-launch rescan documented; dev script copies + clears cache |

---

## 8. Milestone breakdown (what "done" means)

- **M1 Core**: `reflekt_core.dll`, `reflekt-cli` (synthetic video/audio, scene file in → file out), capability probe, validator, logger, store library, unit tests (GoogleTest) + golden-output tests via ffprobe. Verified on your RTX 3080 Ti.
- **M2 Plug-in**: format visible in Export page + AME, scene dropdown/summary/button, push export, cancel, progress, 5.1, markers→chapters, HDR, alpha; install script; manual test script with expected results.
- **M3 Studio**: Quick/Advanced, graph editor, inspectors, Scene Test, library, undo/redo, diff, EN/TR, live sync.
- **M4**: network outputs, post-process, Transcode, installer with host selection + path verification.
- **M5**: benchmarks vs Premiere H.264/HEVC on the same sequence, leak checks (ASan on core, CRT debug heap in plug-in), error pass, README.

---

## 9. Decisions (recorded 2026-10-17)

| # | Decision |
|---|---|
| D1 | **Qt 6.8 LTS + QML** for Studio and Transcode |
| D2 | Schema v1 approved; **snapshot at queue time** scene binding |
| D3 | **Open source, GPL-3** |
| D4 | FFmpeg **8.x shared (avcodec 62)** baseline |

### Consequences of D3 (GPL-3)
- We may bundle a GPL FFmpeg build (x264, x265 included), provided we publish the corresponding source of FFmpeg and every bundled library (or a written offer).
- `libfdk_aac` still cannot be bundled: its licence is GPL-incompatible (`--enable-nonfree`). It stays "build it yourself".
- **Open legal question (not legal advice):** the `.prm` is compiled against Adobe's SDK headers and runs inside proprietary Premiere. Adobe's SDK licence terms can't be relicensed under GPL-3. The usual way to handle this is a GPL-3 §7 *additional permission* that allows linking with the Adobe SDK and host applications. That permission works for our own code, but it can't be added to x264/x265 (we don't hold their copyright). Plan: license our code GPL-3 + that permission. Ship the bundled FFmpeg as a separate, optional component in the installer, and get the arrangement reviewed before the first public release.
- Qt is used under LGPLv3, which is compatible with GPL-3.

### Original options (kept for reference)

- **D1 UI stack** — recommendation **Qt 6.8 LTS + QML (Qt Quick)**: GPU scene graph handles a smooth node canvas; one codebase for Windows/macOS/ARM64; Mica via `DwmSetWindowAttribute(DWMWA_SYSTEMBACKDROP_TYPE)` on a transparent window with solid fallback; built-in accessibility and `QTranslator` for EN/TR; LGPLv3 when dynamically linked. WinUI 3 looks most native on Windows 11 but locks the editor to Windows and has no mature node-canvas control.
- **D2 Schema v1 + scene binding** — approve the schema shape and "snapshot at queue time" behaviour.
- **D3 Licensing model** — closed/commercial (ship LGPL FFmpeg; user unlocks GPL) vs open source GPL-3.
- **D4 FFmpeg baseline** — pin to FFmpeg 8.x (avcodec 62) shared builds.
