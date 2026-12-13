# M5 follow-up: the items M5 left open (December 2026)

M5 ([report](M5-report.md)) closed with five open items. This is where each one stands: the
core tests and deep-RGB fix were done on GitHub's runners and Linux, and the Premiere / Media
Encoder checks were run on the desktop PC (NVIDIA GPU, Media Encoder 2027, idle machine).

| Item | Status |
|---|---|
| Clean re-run of the engine benchmark and the x264 check on an idle machine | **Done on Oct 28.** The M5 report's status line was out of date. Reflekt is within 3 % of the ffmpeg command line for h264_nvenc, hevc_nvenc and x264; the "x264 16 % slower" was noise ([M5](M5-report.md#engine-overhead-vs-the-ffmpeg-command-line)). GitHub's December runs agree for six CPU encoders ([benchmarks-2026-12](benchmarks-2026-12.md#engine-overhead-reflekt-against-the-ffmpeg-command-line)). Nothing in this change touches the engine, so there was nothing new to measure. |
| Audio after a cancelled export | **Done — Premiere's side.** Reflekt's core is bit-identical across cancels in the unit test, and in Media Encoder the first 0.25 s differs by the exact same 37.4 dB both with the audio thread and with `REFLEKT_PR_SERIAL_AUDIO=1` ([A](#a-audio-after-a-cancel)). |
| Super-whites above 940 | **Done — kept through Premiere.** **SDR:** both P010 and float VUYA (`REFLEKT_PR_VUYA=1`) keep luma 64, 940, 1000 and 1019 exact through Premiere/Media Encoder ([B](#b-super-whites-through-premiere)), matching the core tests. **HDR:** nothing to keep above white (Premiere hands HDR over as RGB, where 1.0 is 10,000 nits). **Found and fixed on the way:** white from 16-bit or float RGB landed at 943, not 940 (see below). |
| 10-bit SDR against Premiere at matched settings | **Done.** `bench-b5` (P010, HEVC NVENC Main10 VBR 40/60) matches Premiere's HEVC Main10 hardware export in quality (VMAF 94.18 vs 94.20, PSNR-Y 38.85 vs 38.85), is 3.7 % smaller (40.07 vs 41.59 Mb/s) and slightly faster (11 s vs 13 s, cold and warm) ([C](#c-10-bit-sdr-against-premiere-at-matched-settings)). |
| H.264 NVENC gap (Reflekt 1.2–1.4× Premiere's time) | **Done — closed on an idle PC.** `bench-b1` with the default audio thread matches Premiere's warm H.264 hardware export (9 s vs 9 s); Premiere's audio fetch on the audio thread took only 0.15 s total, not 7.7 s ([D](#d-the-h264-nvenc-gap)). |

## Audio after a cancelled export

**What M5 saw:** in Media Encoder, the export after a cancelled one differed in its first 0.25 s of audio, about 35 dB below the signal. It was identical after that, and identical whatever point the cancel came at.

**What Reflekt keeps between exports:** only the core context (`rk_context`: FFmpeg's libraries, the log, the store). The plug-in makes it once per process. Every export builds its own job, audio renderer, encoder, filter graph and queues, and releases them at the end, cancelled or not.

**New test:** `a cancelled export leaves nothing behind that changes the next export's audio` ([test_encode.cpp](../tests/test_encode.cpp)). On one context it runs:
1. a 2-second export with AAC 320k;
2. a cancelled export, then the same export again, for cancels at frames 4, 23 and 41.

The AAC packets and the decoded sound of every repeat are bit-identical to the first export's. So neither Reflekt's core nor FFmpeg's AAC encoder carries anything across a cancel.

**What's left is Premiere's side.** The 0.25 s is exactly one of the plug-in's audio calls (`GetAudio` for a quarter second), so the first call after a cancel returns slightly different samples. Step A checks that with the audio fetched serially as well.

## Super-whites

**New tests** ([test_superwhite.cpp](../tests/test_superwhite.cpp)). Each frame has four bands at 10-bit luma 64, 940, 1000 and 1019 (the top of limited range). The export is lossless FFV1 10-bit, decoded back:

| Frames from the host | 64 | 940 | 1000 | 1019 |
|---|---|---|---|---|
| P010 (10-bit SDR's first choice) | 64 | 940 | 1000 | 1019 |
| float VUYA (P010's fallback) | 64 | 940 | 1000 | 1019 |

For HDR, Premiere's frames are RGB. RGB at 1.0, 1.05 and 1.2 all land at the same code as white, with 16-bit and with float frames. There is no wrap-around.

### White from deep RGB landed at 943 (FFmpeg): fixed

White at RGB 1.0 should be luma 940. From 16-bit or float RGB it came out at 943:
- **Every deep RGB format did it:** 10-, 12- and 16-bit and float RGB, into 4:2:0 or 4:4:4 YUV, BT.709 or BT.2020. Mid-grey was about 2 codes high (504 for 502), pure red's Cr about 2 high (962 for 960). It is a gain error of about 0.35 %.
- **It is FFmpeg 8.1's swscale, not Reflekt.** The ffmpeg command line gives the same 943. 8-bit RGB gives 940.
- **Where it showed in Reflekt:** HDR exports from Premiere (16-bit RGB by default, float as the fallback), SDR exports on the RGB fallbacks (`REFLEKT_PR_RGB=1`, or when Premiere refuses YUV), and Transcode of deep RGB sources. Premiere's YUV frames (VUYA, P010, planar 4:2:0) never go through this conversion and were exact already.

**The fix (core/src/export.cpp):** deep RGB to YUV now converts in two steps. RGB → 4:4:4 16-bit YUV with swscale's newer code (`flags=unstable`), which is exact, then 4:4:4 → the encoder's format (YUV to YUV, same matrix and range). White lands at 940, and white, black, mid-grey and the primaries are within 0.5 code of the formula (they were up to 3 off). `REFLEKT_ONE_STEP_RGB=1` goes back to the old conversion.

The newer code doesn't clip float RGB the way the old one did (1.2 would have become 1023, −0.1 would have become 0), so float RGB is clipped to 0..1 first. That happens for free while the frame is copied in from Premiere when the export has one video stream and no filter of its own; otherwise it is an extra conversion in the filter graph.

**Speed** (the colour conversion alone, ffmpeg 8.1 on one GitHub Windows runner with 4 vCPUs, 7 interleaved rounds per case, median fps; only the ratios carry over to another machine):

| Frames | One step (before) | Two steps (now) |
|---|---|---|
| 1080p 16-bit RGB (HDR default) | 146 | 190 |
| 4K 16-bit RGB | 38 | 48 |
| 1080p float RGB (HDR fallback) | 194 | 198 |
| 4K float RGB | 49 | 47 |

With a filter in the scene, or more than one video stream, float RGB gets the extra clipping step, about 20 % slower at 1080p than one step.

Tests: "HDR: RGB values outside 0..1 land at black or white and no further" (16-bit, float, and float with a filter) and "HDR: deep RGB colours reach 10-bit BT.2020 YUV within one code value".

## Desktop PC results (2026-12-13)

Measured on the Windows desktop PC (NVIDIA GPU, Adobe Media Encoder 2027, `Bench 1080p60` in `ReflektM2.prproj`) using the scripts in [tests/bench](../tests/bench/README.md) and Reflekt's own FFmpeg (`third_party\ffmpeg\bin\ffmpeg.exe`).

### A. Audio after a cancel

Exported `Bench 1080p60` with `bench-b1` (AAC 320k) fresh, cancelled a second run partway (~25 %, frames 989 / 961), exported again, and compared with `tests/bench/audio_diff.py` — both with the default audio thread and with `REFLEKT_PR_SERIAL_AUDIO=1`:

| Window | Default (audio thread) | `REFLEKT_PR_SERIAL_AUDIO=1` |
|---|---|---|
| 0.00–0.25 s | differs, **37.4 dB** below signal (peak `8.59e-03`) | differs, **37.4 dB** below signal (peak `8.59e-03`) |
| 0.25–0.50 s | differs, 72.8 dB below signal (peak `4.02e-04`) | differs, 72.8 dB below signal (peak `4.02e-04`) |
| 0.50–2.00 s (each 0.25 s) | differs, 71.4–73.4 dB below signal | differs, 71.3–73.4 dB below signal |

**Result:** identical in both modes. The leftover state is Premiere's, not Reflekt's audio thread.

### B. Super-whites through Premiere

Generated `superwhite-bands.mov` (5 s 1080p60 ProRes 422 HQ, Rec.709 limited range) with `tests/bench/superwhite_check.py make`, exported through Media Encoder with `bench-b5` (10-bit SDR HEVC NVENC) on both paths, and checked with `superwhite_check.py check`:

| Band (10-bit luma) | P010 path (`P010 709 frames`) | `REFLEKT_PR_VUYA=1` (`VUYA float 709 frames`) |
|---|---|---|
| 64 | 64.0 (`kept`) | 64.0 (`kept`) |
| 940 | 940.0 (`kept`) | 940.0 (`kept`) |
| 1000 | 1000.0 (`kept`) | 1000.0 (`kept`) |
| 1019 | 1019.0 (`kept`) | 1019.0 (`kept`) |

**Result:** Premiere passes super-whites through intact on both P010 and float VUYA, and Reflekt keeps them exact into the 10-bit output.

### C. 10-bit SDR against Premiere at matched settings

Exported `Bench 1080p60` on an idle PC with `bench-b5` (`R5.mp4`, `hevc_nvenc p010le` Main10, p5, no B-frames, VBR 40/60 Mb/s, GOP 60, AAC 320k) and with Premiere's HEVC Hardware Encoding, Main10, Level 5.1, VBR 1-pass, target 40 Mb/s, AAC 320k (`P5.mp4`), then scored both against the 8-bit FFV1 reference `R4.mkv` with `tests/bench/ame-vmaf.ps1 -Files P5,R5`:

| File | Cold (AME) | Warm (AME) | Size MB | Mb/s | VMAF mean | VMAF 1% low | PSNR-Y |
|---|---|---|---|---|---|---|---|
| **P5** (Premiere HEVC HW Main10) | 13 s | 13 s | 297.4 | 41.59 | 94.20 | 93.08 | 38.85 |
| **R5** (Reflekt `bench-b5`, P010) | **11 s** (10.93 s) | **11 s** (11.03 s) | 286.6 | 40.07 | 94.18 | 93.03 | 38.85 |

- `R5` cold: `push loop timing: 3600 callbacks on 1 thread(s), at most 1 at once; per callback 2.57 ms inside (video push 2.56, audio pull 0.00, max 6.3), 0.35 ms in Premiere between callbacks; 240 audio calls, fetched on the audio thread in 0.115 s (plus 10.16 s waiting for the video)`
- `R5` warm: `push loop timing: 3600 callbacks on 1 thread(s), at most 1 at once; per callback 2.71 ms inside (video push 2.70, audio pull 0.00, max 4.8), 0.25 ms in Premiere between callbacks; 240 audio calls, fetched on the audio thread in 0.150 s (plus 10.26 s waiting for the video)`

**Result:** Reflekt's P010 10-bit SDR path is ~15 % faster than Premiere (11 s vs 13 s, both cold and warm), 3.7 % smaller (40.07 vs 41.59 Mb/s), and matches Premiere's VMAF and PSNR-Y.

### D. The H.264 NVENC gap

Measured `Bench 1080p60` on an idle PC with `bench-b1` (`h264_nvenc` p4, no B-frames, High, VBR 20/30 Mb/s, AAC 320k) against Premiere's H.264 Hardware Encoding (High, VBR 1-pass; AME Match Source target 38 Mb/s):

| Mode | Reflekt `bench-b1` (AME / internal) | Premiere H.264 HW (AME / wall) |
|---|---|---|
| 1. Default (audio on, audio thread) | Cold **9 s** (9.34 s, 385.3 fps) · Warm **9 s** (9.41 s, 382.7 fps) | Cold 11 s (11.39 s) · Warm **9 s** (9.90 s) |
| 2. Audio off (both) | Cold 10 s (9.49 s, 379.2 fps) · Warm **9 s** (9.32 s, 386.3 fps) | Cold **8 s** (9.14 s) · Warm **8 s** (9.15 s) |
| 3. Audio on, `REFLEKT_PR_SERIAL_AUDIO=1` | Cold 14 s (12.98 s, 277.4 fps) · Warm 13 s (13.04 s, 276.1 fps) | *(same as 1)* |

Reflekt `push loop timing` log lines:
- Default cold: `3600 callbacks on 1 thread(s), at most 1 at once; per callback 2.10 ms inside (video push 2.09, audio pull 0.00, max 6.3), 0.40 ms in Premiere between callbacks; 240 audio calls, fetched on the audio thread in 0.147 s (plus 8.679 s waiting for the video)`
- Default warm: `3600 callbacks on 1 thread(s), at most 1 at once; per callback 2.21 ms inside (video push 2.20, audio pull 0.00, max 13.2), 0.31 ms in Premiere between callbacks; 240 audio calls, fetched on the audio thread in 0.153 s (plus 8.746 s waiting for the video)`
- Audio off cold: `3600 callbacks on 1 thread(s), at most 1 at once; per callback 2.23 ms inside (video push 2.22, audio pull 0.00, max 8.7), 0.31 ms in Premiere between callbacks; 0 audio calls`
- Audio off warm: `3600 callbacks on 1 thread(s), at most 1 at once; per callback 2.20 ms inside (video push 2.19, audio pull 0.00, max 6.0), 0.30 ms in Premiere between callbacks; 0 audio calls`
- Serial audio cold: `3600 callbacks on 1 thread(s), at most 1 at once; per callback 2.74 ms inside (video push 2.70, audio pull 0.03, max 14.4), 0.55 ms in Premiere between callbacks; 240 audio calls`
- Serial audio warm: `3600 callbacks on 1 thread(s), at most 1 at once; per callback 2.93 ms inside (video push 2.88, audio pull 0.04, max 17.4), 0.34 ms in Premiere between callbacks; 240 audio calls`

**Result:** on an idle PC, the gap is closed. Reflekt's `bench-b1` with the default audio thread (9.34–9.41 s, AME `00:00:09`) matches Premiere's warm H.264 hardware export (`00:00:09`), and Premiere's audio fetch on the audio thread took only 0.15 s total (not 7.7 s). Disabling audio changed Reflekt by `< 0.1 s` while Premiere dropped ~1 s (`00:00:09` → `00:00:08`).
