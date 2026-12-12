# M5: Benchmarks, leak checks, error handling, README (report, 2026-10-18)

**Status:**
- **Done and measured:**
  - the comparison with Premiere's built-in export in Media Encoder, run twice;
  - leak checks;
  - the error-handling pass;
  - the engine-overhead benchmark.
- **Fixed on the way: Reflekt clipped colours outside the RGB gamut.** Since this fix the plug-in takes Premiere's own YUV frames, which also made it 15–31 % faster (see below).
- **Open:** a clean re-run of the engine benchmark and the x264 check, on an idle machine. *(Done on Oct 28, see "Engine overhead" below. The other open items are tracked in [M5-followup](M5-followup.md).)*

## What was built
| Piece | Where |
|---|---|
| **Benchmark scenes:**<ul><li>H.264 NVENC, HEVC NVENC and x264, all VBR 20/30 Mb/s, GOP 60, AAC 320k, MP4</li><li>an FFV1 + FLAC reference, so outputs can be scored against the exact frames Premiere rendered</li></ul>Not shipped: they are installed only for the benchmark. | [tests/bench/make-bench-scenes.py](../tests/bench/make-bench-scenes.py), `tests/bench/scenes/` |
| **Engine benchmark:**<ul><li>A 30 s 1080p60 ProRes 422 HQ 10-bit source with noise.</li><li>Encoded by `reflekt-cli transcode` and by the ffmpeg command line with the same settings; best of 2 runs.</li><li>Reports fps, size and VMAF.</li><li>Before VMAF, both files get the same BT.709 tags. Reflekt tags its output and the source is untagged, which otherwise makes ffmpeg convert one side's matrix and score bit-identical pixels as 56.</li></ul> | [tests/bench/engine-bench.ps1](../tests/bench/engine-bench.ps1) |
| `reflekt-cli probe <file>` and `reflekt-cli transcode <scene> -i <in> -o <out>` | [cli/main.cpp](../cli/main.cpp) |
| **Soak test `reflekt-soak [iterations]`:**<ul><li>Each iteration runs, in one process: an export (cycling x264 MKV, ProRes MOV and x265 MP4, with every 7th cancelled mid-way), a file transcode, then validate, summary, hints and probe.</li><li>Samples private memory, handles and threads every 25 iterations.</li><li>Fails if the second half grows by 10 MB or more, by 20 or more handles, or by more than 2 threads.</li></ul> | [tests/soak.cpp](../tests/soak.cpp) |
| **AddressSanitizer build:** `-DREFLEKT_ASAN=ON` (MSVC `/fsanitize=address`) in its own build folder. | [CMakeLists.txt](../CMakeLists.txt) |
| **Error-handling tests:** 9 failure cases (below). | [tests/test_errors.cpp](../tests/test_errors.cpp) |
| **Readable encoder-option errors:** when an encoder won't open, each scene option is tried on a scratch context and the bad one is named, for example `Option crf = "not-a-number" isn't valid for libx264 (expects a number from …)`, with the encoder's own range, or the list of allowed values. | [core/src/export.cpp](../core/src/export.cpp) |
| **FFmpeg already loaded from another folder:** the message now names both folders and says a restart is needed. | [core/src/ffload.cpp](../core/src/ffload.cpp) |
| **YUV frames from Premiere:**<ul><li>8-bit SDR exports ask Premiere for `VUYA_4444_8u_709` instead of 8-bit BGRA. Before, YUV values outside the RGB gamut were clipped on the way through RGB; now they pass through unchanged.</li><li>If Premiere refuses VUYA or delivers another format, the plug-in retries with BGRA, as the 16-bit path already falls back to float.</li><li>`REFLEKT_PR_RGB=1` forces the old path for comparisons.</li><li>10-bit SDR asks for `VUYA_4444_32f_709` (see below); HDR still uses float BGRA.</li></ul> | [plugin/src/render.cpp](../plugin/src/render.cpp) |
| **10-bit SDR from P010, or float YUV:**<ul><li>When every output is SDR 4:2:0 at 10 bits or less (the core's `chroma420deep` hint), 10-bit exports ask Premiere for P010 (`YUV_420_MPEG4_FRAME_PICTURE_BIPLANAR_10u_as16u_709`). That is 3 bytes per pixel, and the core copies it as is.</li><li>`GetYUV420PlanarBuffers` returns its luma plane and its interleaved Cb/Cr plane. Round 11 confirmed the layout in Premiere: top-down, 10-bit values in the high bits, one stride for both planes.</li><li>Other 10-bit SDR exports (and the P010 fallback) ask for `VUYA_4444_32f_709` instead of 16-bit BGRA. Either way, out-of-gamut colour and super-whites are no longer clipped through RGB.</li><li>The core converts it (SSE4.1) to 16-bit limited-range YUVA 4:4:4; values above white are kept up to Y ≈ 1.09, the most limited range holds.</li><li>Fallbacks: P010 refused → float VUYA → 16-bit BGRA → float BGRA. `REFLEKT_PR_VUYA=1` skips P010, and `REFLEKT_PR_RGB=1` forces 16-bit BGRA.</li><li>Harness, 1080p60, Reflekt's own copy per frame: P010 1.7 ms, float VUYA 3.5–3.9 ms (plus 1.3 ms conversion), 16-bit BGRA 8.0 ms (plus 3.5 ms).</li></ul> | [core/src/frames.cpp](../core/src/frames.cpp) |
| **Harness, new cases:**<ul><li>a 64×64 out-of-gamut patch (Y/U/V 145/54/34) must survive exactly; forcing RGB must clip it, which proves the check works;</li><li>the host refuses VUYA;</li><li>the host delivers BGRA anyway.</li></ul>The mock now implements `ResetAudioToBeginning`. | [tests/prm_host/](../tests/prm_host) |
| `tests/bench/ame-vmaf.ps1`: scores the Media Encoder outputs against the lossless reference | [tests/bench/ame-vmaf.ps1](../tests/bench/ame-vmaf.ps1) |

## Measured

### Reflekt vs Premiere's built-in export (Media Encoder 26, real Premiere project)
**Setup:**
- Sequence "Bench 1080p60": 60 s, 1920×1080 at 60 fps, Rec.709, stereo, no effects.
- Premiere's presets: H.264 and HEVC hardware, H.264 software. Reflekt's scenes: h264_nvenc, hevc_nvenc and libx264 medium.
- All at 20 Mb/s VBR (max 30), GOP 60.
- Max Render Quality, Max Depth and Use Previews were off.
- Times are AME's own "Encoding Time" for 3,600 frames, queued one after another.
- Run 1 used the old RGB plug-in, at 8:01 PM. Run 2 used the YUV plug-in, at 8:48 PM, with Discord and Codex closed.

| Job | Run 1 | Run 2 | Run 2 repeat | VMAF (run 2) | PSNR-Y | Mb/s |
|---|---|---|---|---|---|---|
| Premiere H.264, hardware | 14 s | 16 s | **9 s** | 97.93 | 53.59 | 21.16 |
| Premiere HEVC, hardware | 17 s | 19 s | – | 97.78 | 52.98 | 21.50 |
| Premiere H.264, software | 61 s | 70 s | – | 97.67 | 52.45 | 20.31 |
| Reflekt h264_nvenc | 33 s | 28 s | **16 s** | 97.82 | 53.33 | 20.29 |
| Reflekt hevc_nvenc | 26 s | **21 s** | – | 97.71 | 52.83 | 20.70 |
| Reflekt libx264 medium | 73 s | **53 s** | – | 97.79 | 52.90 | 20.28 |
| Reflekt FFV1 (reference) | 117 s | 81 s | – | – | – | 64 |

- **Quality is about the same.** Every output scores VMAF 97.7–97.9, measured against the run-2 FFV1 file, which holds Premiere's own YUV frames losslessly.
  - Premiere's hardware encoders spend 4–6 % more bits: they overshoot the 20 Mb/s target more.
  - The 1 %-low VMAF is 96.8–97.3 for every encoder.
  - The sequence is a synthetic, almost static test pattern, so these scores say little about real footage.
  - **These figures replace an earlier set that was wrong** (VMAF 86.0 for all). R4.mkv has millisecond timestamps (0, 17, 33 ms…) and the MP4s exact 1/60 s ones. libvmaf pairs frames by timestamp, so most frames were scored against the previous reference frame; even a QP 12 encode scored 86. `ame-vmaf.ps1` now renumbers both inputs by frame index.
- **Speed:**
  - **Software H.264:** Reflekt's x264 is 24 % faster than Premiere's (53 s vs 70 s).
  - **HEVC NVENC:** Reflekt is within 10 % (21 s vs 19 s).
  - **H.264 NVENC:** Premiere is still faster (9 s vs 16 s on the warm repeat).
    - During Reflekt's repeat, NVENC was at 97 % and the CPU at 73 %: the GPU encoder was the limit.
    - Explained and mostly closed since: see "H.264 NVENC gap" below.
- **Run 1 vs run 2, Reflekt only:** 15–31 % faster with YUV frames. Run 1's CPU was pegged at 99 % on the Reflekt NVENC job; run 2's was 73 %.
- Premiere's H.264 came out as Main profile in run 1 and High in run 2 (preset default), so its run-1/run-2 times aren't like for like.
- Background load wasn't zero: about 20 % CPU between runs in run 2.
- Raw data: AME log excerpts and load samples in `Videos\reflekt-bench-2\load-samples.csv`; VMAF in `build/bench/ame-vmaf.md`.

### H.264 NVENC gap (follow-up)
- **Cause 1, the scene's settings (the main one):**
  - Reflekt's bench scene used NVENC preset p5 plus FFmpeg's default 3 B-frames.
  - Premiere's output has no B-frames and a 30-frame GOP. Otherwise both are High@4.2, CABAC, 8x8 transforms and one slice.
  - Swept with the ffmpeg CLI on R4:

    | Preset | fps | VMAF | PSNR-Y |
    |---|---|---|---|
    | p5 | 237 | 97.82 | 53.06 |
    | p4 | 415 | 97.81 | 52.91 |
    | **p4, no B-frames** | **447** | **97.87** | **53.45** |

  - **bench-b1 now uses p4 without B-frames.**
  - **bench-b2 (HEVC) now uses p5 without B-frames:** 312 → 347 fps, VMAF 97.71 → 97.74, PSNR-Y 52.58 → 52.70. p4 was faster but lost a little.
- **Cause 2, a CPU limit of about 340 fps on the VUYA path:**
  - swscale's VUYA → yuv420p conversion costs about 9 ms of CPU per frame (no fast path for packed VUYA).
  - It ran on the encoder's thread, with one swscale slice per logical core.
  - **Fix in `export.cpp`:**
    - the video filter graph now runs on its own thread, ahead of the encoder;
    - swscale uses one slice thread per physical core.
  - A/B, p4, static VUYA: serial 370 fps, pipelined 400. Neither change helps on its own (serial with 6 threads: 347).
- **Before → after, `reflekt-cli`:**
  - static VUYA source: 243 → 400 fps (15.1 → 9.3 s);
  - transcode of R4: 15.5 → 10.3 s, VMAF 97.82 → 97.87.
- **Confirmed in Media Encoder:** see "Frame handoff from Premiere" below. R1 went 16–28 s → 13–14 s.
- **Faster VUYA conversion (`core/src/vuya420.cpp`):**
  - SSE4.1 code replaces swscale for Premiere's VUYA 8-bit → yuv420p when no user filter or matrix/range change is involved.
  - It uses the same filter as swscale (bicubic a = −0.6, 8 taps), so luma is identical and chroma within ±1 level.
  - With a single video chain the frame is converted in the push call, straight from Premiere's buffer, so the 8 MB copy is skipped.
  - `REFLEKT_NO_FAST_VUYA=1` turns it off.
  - h264_nvenc p4, static VUYA, with background load:

    | | Median fps | Best fps | CPU per frame |
    |---|---|---|---|
    | before | 304 | 327 | 17.2 ms |
    | after | 407 | 444 | 7.7 ms |

  - Less than half the CPU per frame, which leaves more of the CPU to Premiere's rendering in Media Encoder.

### Frame handoff from Premiere (rounds 3–5)
Premiere pushes frames by calling the plug-in's callback **serially**: one thread, one call at a time. Whatever the callback spends is time Premiere isn't rendering. Every Reflekt export now logs a "push loop timing" line that splits it up.

Same sequence and jobs as above, R1 = Reflekt h264_nvenc, P1 = Premiere H.264 hardware. Idle PC; cold run / warm repeat.

| Round | Plug-in | R1 | P1 | Reflekt's export | Inside callback (video / audio) | Premiere between callbacks |
|---|---|---|---|---|---|---|
| 3 | VUYA + p4, no B-frames, SIMD VUYA | 18 / 17 s | 10 / 10 s | 17.3 / 17.0 s | not measured | – |
| 4 | **planar 4:2:0 frames** | 14 / 14 s | 11 / 10 s | 13.6 / 13.7 s | 3.34 ms (1.48 / 1.86) | 0.31 ms |
| 5 | **quarter-second audio fetches** | 13 / 14 s | 11 / 10 s | 13.0 / 13.2 s | 2.22 ms (1.83 / 0.38) | 0.98 ms |
| 6 | **reused frame buffers** | **13 / 13 s** | 11 / 10 s | **12.5 / 12.3 s** | 1.96 ms (0.93 / 1.02) | 1.10 ms |
| 7 | same build, audio off | 11 / 11 / 11 s | 10 s | **10.6 / 10.5 / 10.4 s** | 1.1 ms (1.1 / –) | 1.7 ms |
| 8 | **audio on its own thread** | 13 / 12 / 12 s | 11 / 9 s | **12.3 / 12.0 / 11.8 s** | 1.0 ms (1.0 / 0.00) | 1.8 ms |

- **Planar 4:2:0 (round 4):** when the scene encodes 8-bit 4:2:0 (the core sets a `chroma420` hint), the plug-in asks Premiere for `YUV_420_MPEG2_FRAME_PICTURE_PLANAR_8u_709` and reads its three planes directly. No VUYA conversion, a third of the bytes. Falls back to VUYA, then BGRA, if Premiere refuses. 4:4:4 outputs still get VUYA, so no chroma is lost.
- **Audio (round 5):** `GetAudio` costs about 1.7 ms per call in Premiere whatever the size. It's now called for up to a quarter second (12,000 samples) at a time: 240 calls instead of 3,600. If Premiere refuses a large call the plug-in drops to one frame per call, rewinds and skips to where it was.
  - Audio pull fell from 1.86 to 0.38 ms per frame, but Premiere's own time between callbacks rose from 0.31 to 0.98 ms, so the export gained only 0.4–0.6 s.
  - **The audio is sample-identical** to round 4's one-frame-per-call output (same MD5 of the decoded track), 2,880,000 samples, 60.000 s for both streams.
- **What's left:** Reflekt is 1.2–1.4× Premiere's time. The CPU is at 90–100 % during R1 and NVENC at about 65 %, so the limit is now CPU-side, shared between Premiere's rendering and Reflekt's video push (about 1.5–1.8 ms per frame).
- **Reused frame buffers (round 6):** each handed-over frame used to get a fresh 3 MB buffer; Windows mapped and zeroed it every time. A buffer pool halves the copy (harness 0.73 → 0.34 ms; Media Encoder 1.5–1.8 → about 1.0 ms per frame, where Premiere's freshly rendered frame isn't in cache).
- **New log lines** split each frame's time inside the core (copy, queue wait, filter, encoder) and, from the next install, the CPU time between Premiere and Reflekt's own threads. In round 6 the encoder was busy only about half the time.
- **Audio is the rest of the gap (round 7):** without audio Reflekt takes 10.4–10.6 s, against Premiere's 10 s with audio. An audio-only export takes 7.7 s with the CPU idle: Premiere's audio render waits about 32 ms per quarter-second call, and those waits sit inside the serial push loop.
- **Audio on its own thread (round 8):** the push callback now only copies the frame (1.0 ms, slowest call 4–8 ms instead of ~50). The audio is bit-identical to round 6, and Cancel removes the partial file and leaves Media Encoder responsive. The export gained only ~0.5 s, because the audio side is now limited by **FFmpeg's AAC encoder**: its thread used 10–11 CPU-seconds in a 12-second export (native AAC at 320 kb/s, twoloop coder; its `fast` coder costs about half). Switching the presets' coder is a quality decision, not made yet. *(December 2026: measured on GitHub, the encoder costs only 1.3–1.8 CPU-s per minute and runs on Reflekt's worker thread, so this thread's time is mostly Premiere's audio render; the presets keep `twoloop`. See [benchmarks-2026-12](benchmarks-2026-12.md#audio-path-cpu-time-per-minute-of-sound).)*
- **After a cancel, the next export's first 0.25 s of audio differs slightly** (difference about −35 dB below the signal; identical after that, and identical for cancels at different points). Probably state Premiere keeps across a cancel; not yet ruled out with `REFLEKT_PR_SERIAL_AUDIO=1`. *(December 2026: a test now shows Reflekt's side carries nothing across a cancel. See [M5-followup](M5-followup.md#audio-after-a-cancelled-export).)*
- Logged blip sizes are 801 / 12,001 samples (Premiere's `GetMaxBlip` rounds up); the samples actually delivered total exactly 2,880,000.
- Raw data: `Videos\reflekt-bench-4\`, `Videos\reflekt-bench-5\` (outputs and `load-samples.csv`).

### 10-bit SDR from float VUYA (round 9, Media Encoder 26)
"Bench 1080p60" (3600 frames), Reflekt preset "YouTube 1080p60 · NVENC HEVC (SDR)" (hevc_nvenc CQ 19, p010le). The Premiere comparison uses its own HEVC export: Hardware Encoding, Main10, VBR 40 Mb/s.

| Job | Frames from Premiere | AME time | Host push per frame | Filter per frame | Process CPU |
|---|---|---|---|---|---|
| Reflekt, new path (2 runs) | VUYA float 709 | 37 / 38 s | 9.0–9.4 ms | 3.2–3.3 ms | 159–166 s |
| Reflekt, old path (`REFLEKT_PR_RGB=1`) | BGRA 16 | 45 s | 11.7 ms | 5.6 ms | 252 s |
| Premiere's HEVC | – | 16 s | – | – | – |

- Premiere delivered float VUYA on the first request. There were no WARN lines and no fallback.
- Tags in the file: tv, bt709. 3600 frames, and the audio is bit-identical to rounds 6–8. A frame at 10 s looks the same as Premiere's output.
- **Out-of-range values are kept now.** Over the first 300 frames:
  - Y goes down to 56 (the old path stopped at 87);
  - U spans 0–1019 (old path 30–984);
  - V spans 3–1023 (old path 55–970).
- No super-white above 940 appeared in either file, so the super-white case is still unproven on this source.
- **The new path is about 18% faster and uses a third less CPU, but it is still 2.3× slower than Premiere.** The host-thread copy (9 ms × 3600 ≈ 32 s) is the whole limit; the filter and NVENC wait only 0.01 ms. In the harness the same copy takes 3.5 ms. In Premiere the 33 MB float frame is presumably not in cache, and it is read on one thread at about 3.7 GB/s.
- Raw data: `Videos\reflekt-bench-9\`.
- **Round 10, threading the conversion didn't help.**
  - With 3 threads plus streaming loads the export took 37.4–37.7 s and the push 9.4–9.6 ms per frame. At 1 thread it was 36.0 s and 9.0 ms.
  - The 3 threads halved the host thread's own CPU, but the whole process used about 25% more CPU (200 against 159 CPU-s).
  - The output was bit-exact with round 9 at both thread counts.
  - So reading Premiere's frame runs at about 3.5 GB/s however many threads share it. Round 8's planar 8-bit frames read at the same rate.
  - Both changes were reverted. The only lever left is fewer bytes per frame.
- **Round 11, P010 layout probe.** A one-off build asked Premiere for P010 and logged its first frame:
  - P010, 1920×1080, row bytes 3840 for both planes. The chroma plane starts right after luma, and `GetYUV420PlanarBuffers` returned both pointers (the third one is null).
  - `GetSize` reports one spare row at the end.
  - The sample values at four positions match the encoded output: bit-exact on the plain top and bottom bands, within compression error mid-frame. So the rows are top-down and Cb comes before Cr.
  - The export then fell back to float VUYA and was bit-exact with round 10.
  - That probe build is replaced by the P010 path above.
- **Round 12, P010 path: 23 s (both runs), against 37 s for float VUYA and 16 s for Premiere's HEVC.**
  - The push takes 5.8 ms per frame, of which about 4.3 ms is waiting for queue room. The filter thread uses 0.1 CPU-s, because P010 goes to the encoder unconverted.
  - The whole process uses 38 CPU-s, against 171 CPU-s on the float path.
  - **NVENC is now the limit:** 6.1 ms per frame, at 95–99% for the whole run.
  - The remaining gap to Premiere comes from the encoder settings: this preset uses p6, CQ 19, while Premiere's was VBR 40 Mb/s at its own preset. It isn't frame handoff.
  - Output: tv/bt709, 3600 frames. Sampled bar colours are identical to round 9 and to Premiere's own export.
  - Chroma now spans 25–1007 (float path 0–1023, Premiere 43–993). Premiere subsamples P010 with its own filter, which overshoots less at colour edges than swscale's bicubic does from 4:4:4. Out-of-gamut values still pass (below 64 and above 960).

### Colour bug found by the comparison
- **Symptom:** the first run's VMAF scored every Premiere output about 10 dB PSNR below Reflekt's. Premiere's three encoders scored nearly identically, so the gap couldn't be compression.
- **Diagnosis:** sampling the raw YUV of a saturated green bar (frame 300) gave:
  - the source clip and Premiere's outputs: 145/54/34;
  - Reflekt's outputs: 149/55/42.
- **Cause:**
  - That green lies outside the RGB gamut.
  - Reflekt asked Premiere for 8-bit BGRA, so the colour was clipped on the way to RGB and converted back to a different YUV value.
  - Premiere's own encoders never leave YUV.
  - Any real footage with super-whites or very saturated colours was affected the same way.
- **Fix:** see "YUV frames from Premiere" above.
- **Verified in real Premiere (run 2):** every Reflekt job logged "VUYA 709 frames", and every output, Premiere's and Reflekt's, now has 145/54/34.
- **Run 1's VMAF numbers are invalid** and are kept only as `build/bench/ame-vmaf-run1-invalid.md`. Its reference had gone through Reflekt's RGB conversion.

### Engine overhead vs the ffmpeg command line
Same source (30 s 1080p60 ProRes 422 HQ with grain), same encoder settings, same FFmpeg 8.1 build. Re-run on an idle PC (Oct 28), 2 runs each:

| Encoder | Reflekt fps | ffmpeg CLI fps | Reflekt ÷ ffmpeg | Size (both) | VMAF (both) |
|---|---|---|---|---|---|
| h264_nvenc | 250.4 | 256.3 | 0.98 | 72.4 MB | 98.03 |
| hevc_nvenc | 259.1 | 267.3 | 0.97 | 73.7 MB | 97.84 |
| libx264 medium | 35.4 | 35.1 | **1.01** | 72.7 MB | 97.16 |

- Reflekt is within 3 % of ffmpeg for every encoder, with identical sizes and scores.
- **The earlier "x264 16 % slower" was measurement noise:** that run overlapped the Media Encoder benchmark queue. Nothing needed fixing.
- The VMAF column now uses the fixed tagging (both inputs labelled BT.709); the earlier 56-vs-97 mismatch is gone.
- Raw data: `build/bench/engine.md`, `build/bench/engine-run.log`.

### Leaks and memory errors
- **Soak, 900 iterations** (about 2,700 exports and transcodes):
  - **Second half: −1.5 MB private memory, +0 handles, −2 threads, 0 failures.**
  - Memory settles at about 90–95 MB after about 150 iterations.
  - Handles stay at 319.
  - Threads return to 1 between jobs, so no encoder, writer or transcode thread is left behind.
  - The occasional low readings (25–60 MB) are the heap returning memory, not a reset.
  - Raw output: `build/bench/soak-900.txt`.
- **AddressSanitizer:** the full core suite (63 test cases, 303 assertions) is clean.
  - The one report it made was in a test: it passed `out_path("store").c_str()`, a temporary, as the store folder. Fixed.
  - No core bug was found.
  - On Windows, ASan finds use-after-free, overflows and double frees, but not leaks. The soak covers leaks.

### Error-handling pass
Every case must give a readable reason, must not crash, and must not leave a partial file. All pass.

| Case | Result |
|---|---|
| Output on a drive that doesn't exist | Refused at start; the message names the path |
| Output file held open by another program | Refused; that program's file is untouched |
| Invalid characters (`: * ?`) from file-name tokens | Replaced; export succeeds |
| Frame size the encoder refuses | Readable error; no file left |
| Unknown encoder option | Logged as a warning; export continues |
| Bad option value (`crf=not-a-number`) | Refused, naming the option and its valid range |
| Broken scene JSON, wrong node types, wrong ABI version | Refused with a reason |
| FFmpeg folder with no FFmpeg in it | `RK_E_FFMPEG_MISSING` naming the folder (or the already-loaded message) |
| Null handles and arguments on every export, transcode and probe call | Refused, no crash |
| Push after cancel, finish twice, destroy mid-export | `RK_E_CANCELLED`, the same answer again, threads joined, partial file removed |

### Regression
- CTest 4/4 on the normal build: `reflekt-tests` 63, `studio-tests`, `transcode-tests` and `reflekt-clash-test`.
- Plug-in harness: all checks pass, including the YUV cases, planar 4:2:0 and its fallbacks, 4:4:4 → VUYA, and audio checksums identical across quarter-second calls, one-frame calls and a host that refuses big calls.
- The installed `Reflekt.prm` and `reflekt_core.dll` are byte-identical to the tested build.

## Not verified yet
- **Remaining H.264 NVENC gap in Media Encoder (12.3–12.8 s vs 10–11 s): audio.** With audio off Reflekt takes 10.4 s (round 7). Premiere's audio render is latency-bound (~32 ms per quarter-second call, CPU idle) and runs serially inside the push loop. Audio is now fetched on its own thread (round 8, works in Media Encoder); the remaining audio cost is FFmpeg's AAC encoder. *(Corrected in [benchmarks-2026-12](benchmarks-2026-12.md#audio-path-cpu-time-per-minute-of-sound): it is mostly Premiere's own audio render.)*
- **10-bit SDR against Premiere at matched settings:** with P010 it takes 23 s against Premiere's 16 s (round 12), and NVENC is the limit. The two exports used different rate control and preset, so a like-for-like comparison is still to do.
- **Super-whites:** out-of-gamut chroma and sub-black luma survive the float VUYA path (round 9). The bench source had no luma above 940, so super-white survival is unproven in Premiere, for P010 as well as float. The pull fallback with float VUYA isn't covered by the harness. *(December 2026: proven in the core for P010 and float VUYA, still to check in Premiere. See [M5-followup](M5-followup.md#super-whites).)*
- **Leak checks inside Premiere itself** (a long session with many exports). The soak runs the same core in a test process, not in Premiere's.
