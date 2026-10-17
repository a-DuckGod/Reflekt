# M1 — Core engine: report (2026-10-17)

## What was built
| Piece | Where |
|---|---|
| `reflekt_core.dll`: stable C ABI | [include/reflekt/reflekt.h](../include/reflekt/reflekt.h), [core/src/api.cpp](../core/src/api.cpp) |
| FFmpeg loader: delay-loaded, loaded by full path, ABI check, delay-load hook | [core/src/ffload.cpp](../core/src/ffload.cpp), [cmake/FFmpeg.cmake](../cmake/FFmpeg.cmake) |
| Scene model: parse, migration chain, read-only newer files, graph resolution | [core/src/scene.cpp](../core/src/scene.cpp) |
| Validator (one rule set for every host) | [core/src/validate.cpp](../core/src/validate.cpp) |
| Capability probe: encoders, filters, muxers + AVOption tables, live HW probing, system info | [core/src/probe.cpp](../core/src/probe.cpp) |
| Executor: worker per encoder chain, bounded queues, fan-out to many muxers/outputs, chapters, HDR side data, MKV attachments, cancel + partial-file cleanup | [core/src/export.cpp](../core/src/export.cpp) |
| Host frame import (BGRA 8/16/32f, VUYA 8, YUV 4:2:0 8/10, P010) | [core/src/frames.cpp](../core/src/frames.cpp) |
| Preset store: atomic writes, revisions, history, optimistic concurrency | [core/src/store.cpp](../core/src/store.cpp) |
| Phase logger (+ FFmpeg log routing, log files, retention) | [core/src/log.cpp](../core/src/log.cpp) |
| Filename tokens | [core/src/tokens.cpp](../core/src/tokens.cpp) |
| `reflekt-cli`: info / caps / hw / validate / encode / store-save / store-list | [cli/main.cpp](../cli/main.cpp) |
| Test suite (doctest): 42 cases, 182 assertions | [tests/](../tests) |

## What I compiled, ran and tested (measured)
- **Build:** MSVC 19.44, C++20, `/W4`. Clean rebuild has **0 warnings**.
- **Tests:** `reflekt-tests` passes **42/42 cases (182 assertions)**. It also passed 5 consecutive runs and `ctest`. A full run takes about 5–7 s.
  - **Scenes:** parsing, rejection of broken files, newer-version files opening read-only, the migration guard, unconnected inputs ignored, disabled paths dropped, loops and double links detected, one encoder feeding two muxers, overrides.
  - **Validation (against the real FFmpeg build):**
    - codec/container mismatch flagged, and the override works
    - 10-bit with an 8-bit-only encoder
    - unsupported pixel format
    - HDR at 8 bits
    - GPL-only, nonfree and missing encoders
    - live hardware checks: `av1_nvenc` correctly reported unusable on the 3080 Ti
    - experimental encoders need opt-in
    - unknown and multi-input filters rejected
    - stream limits for image formats
  - **Encodes, checked with ffprobe:**
    - x264 + AAC in MP4: frame count and colour tags correct
    - ProRes 422 HQ + PCM 24-bit
    - FFV1 is bit-exact lossless: decoded hash matches a raw reference
    - 3 host audio tracks → 3 streams with languages; a missing host track or an unconnected input adds no stream
    - 5.1 audio, and the 5.1 → 5.1(side) relabel
    - chapters from markers
    - one encode written to two files
    - two outputs pointing at the same file are refused
    - HDR10 via x265: PQ / BT.2020 tags, mastering display, MaxCLL 1000 / MaxFALL 400
    - 16-bit, float, VUYA and 10-bit host frames
    - interlaced top-field-first MPEG-2 in MPEG-TS
    - scale + hqdn3d filters
    - animated GIF
    - cancel removes the partial file
    - an encoder error fails cleanly
    - null output (Scene Test mode)
    - NVENC HEVC Main 10
  - **Repeatability:** the same scene and frames give identical encoded packets; with `+bitexact` the whole file is byte-identical.
  - **Process isolation:** FFmpeg DLLs come from Reflekt's own folder, not from the other FFmpeg 8 on your PATH.
- **Hardware probe** (live, this PC, the whole scan takes ~1.2–1.4 s):
  - usable: `h264_nvenc`, `hevc_nvenc`, `h264_mf`, `aac_mf`, `mp3_mf`
  - `av1_nvenc`: "No capable devices found"
  - QSV: "Error creating a MFX session" (iGPU not active)
  - AMF: no AMD device
  - Vulkan / D3D12 / VAAPI encoders: marked as not supported yet
- **Throughput** (1080p59.94, 600 frames, HEVC 10-bit NVENC p6 + AAC → MP4; `--static-source`, so the test-pattern cost is excluded):

  | Frames from the host | fps |
  |---|---|
  | BGRA 8-bit | **156** |
  | P010 (what Premiere can supply directly) | **161** — the NVENC p6 limit |
  | BGRA 32-bit float | **91** — CPU-conversion bound; it was 67 before threaded swscale |

- The YouTube library preset produced a valid file: HEVC Main 10, 600 frames, BT.709/TV, 3 chapters, `moov` before `mdat` (faststart).

## What is not verified yet
- Nothing ran inside Premiere or AME. That is M2.
- Network outputs (SRT/RTMP/UDP) are implemented through `avio_open2` but not tested. That is M4.
- Post-processing: the node is parsed, and the validator warns that it will be skipped. That is M4.
- MKV attachments: implemented, no test yet.
- Several host tracks mixed into one input node: currently uses the first track and logs a warning.
- No leak or AddressSanitizer run yet. That is M5.
- Not compared against Premiere's built-in H.264/HEVC export yet. That is M5.

## Problems found and fixed during M1
1. **Another FFmpeg 8 on your PATH** (`C:\Program Files\FFmpeg 8`) was getting into our process. That is risk R3, now observed for real. Cause: BtbN's import libraries are MinGW-built, and MSVC silently ignores `/DELAYLOAD` for those. Fix: generate MSVC import libraries from the shipped `.def` files. Verified with `dumpbin` and by a test.
2. **5.1(side) relabel** fed mismatched frame layouts into the filter graph. Fixed: frames now carry the layout the source was configured with.
3. **Test-pattern generator** took ~92 ms per frame and was hiding the engine's speed. It now renders the background once and redraws only the moving parts.

## Known issues / next
- **DLL clash inside Premiere (needed for M2):** loading by full path plus the delay-load hook protects reflekt_core's own imports. A *second* FFmpeg plug-in loaded first (Voukoder Pro is installed here) can still capture `avutil-60.dll` for *our* `avcodec-62.dll`'s own imports. Proper fix: ship FFmpeg with renamed DLLs (`--build-suffix`), or use an activation-context manifest. To be validated inside Premiere.
- **VUYA 32f host frames** are not supported yet. Premiere can supply P010 directly instead (confirmed in the SDK headers).
- **Faster float path:** GPU-side conversion for NVENC (CUDA upload + `scale_cuda`) is planned for M5.
