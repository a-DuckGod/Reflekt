# Benchmarks — December 2026

Most of these were measured on GitHub's hosted runners, not on a desktop PC:
- **Windows jobs:** Windows Server 2025 with 4 vCPUs. Run 1 got an Intel Xeon Platinum 8573C and run 2 an AMD EPYC 9V45.
- **AAC test:** Ubuntu with 4 vCPUs.
- **No GPU** on either, so NVENC isn't measured there. Reflekt's own overhead is.

On the runners FFmpeg is 8.1.4 (BtbN GPL builds). The scripts and how to rerun them are in [tests/bench](../tests/bench/README.md). Their numbers are all in the runs' `bench-engine` and `bench-aac` artifacts, which are kept for 90 days:
- [run 1](https://github.com/a-DuckGod/Reflekt/actions/runs/48804693086): engine, formats and AAC;
- [run 2](https://github.com/a-DuckGod/Reflekt/actions/runs/48809065728): everything, plus an A/B against `main`;
- [run 3](https://github.com/a-DuckGod/Reflekt/actions/runs/48815880588): the size limit after the SVT-AV1 fix.

Three sections need a GPU, Premiere or both, so they were measured on the dev PC: Core i5-14600KF (14 cores, 20 threads), RTX 3080 Ti with NVIDIA driver 621.47, Media Encoder 2027, FFmpeg 8.1.3. They say "desktop PC" in their titles.

## In short

- **Engine: no measurable overhead.** Reflekt's transcode engine runs at the ffmpeg command line's speed (within 1–2.6 %) for x264, x265, SVT-AV1, ProRes, DNxHR and FFV1. It writes the same files: same size, same PSNR-Y.
- **AAC: keep `twoloop`, FFmpeg's default.** `fast` saves 41–56 % of the encoder's CPU but scores 0.2–0.3 lower (ViSQOL MOS) at every bitrate. `fast` at 320k sounds about like `twoloop` at 160k.
- **Audio in Premiere: the encoder isn't the bottleneck M5 took it for.**
  - Reflekt's audio path costs what ffmpeg's does: 1.3–1.8 CPU-seconds per minute of sound for AAC 320k.
  - That work runs on Reflekt's worker thread, not the plug-in's audio thread.
  - So the 10–11 s M5 saw on that thread is mostly Premiere's own audio render: about 7.7 s per minute of sound, measured by the plug-in.
- **HDR frames: 16-bit beats float, and is now the default.**
  - With 16-bit BGRA Reflekt does half the work on Premiere's thread at 4K: 12.7 → 5.7 ms per frame on the EPYC, 23.3 → 13.3 ms on the Xeon. The total also drops.
  - In Media Encoder the picture matched the float export to within one code value, and the export ran 48 % faster.
- **Size limit (new): never over the target.**
  - x264 and x265 land at 95–96 % of the target.
  - SVT-AV1 used only 69–72 % of the budget. With `undershoot-pct=0`, which Reflekt now sets, it uses 91–92 % (run 3), still under.
  - In Reflekt Transcode, x264 and x265 now run two passes and land at 95–97 % of a limit where one pass reached 93 %.
- **GPU decoding in Transcode (new): worth it for HEVC.**
  - HEVC 10-bit 4K sources decode on the GPU as fast as on the 14-core processor or faster, with 24–86 % less processor time.
  - The processor decodes H.264 faster than the GPU, so the default decodes only HEVC on the GPU.

## Engine overhead: Reflekt against the ffmpeg command line

**Setup:**
- **Source:** 10 s of 1080p60 ProRes 422 HQ 10-bit with grain, plus a 440 Hz tone.
- **Method:** `reflekt-cli transcode` against `ffmpeg` with the same encoder settings. Three runs each, taken in turns; speed comes from each side's fastest run, since other jobs on a shared runner only add time.
- **Reading the table:** above 1 means Reflekt is faster.

| Encoder | Xeon 8573C | EPYC 9V45 | Same size and PSNR-Y |
|---|---|---|---|
| libx264 medium, VBR 20 Mb/s | 0.998 | 0.991 | yes |
| libx265 fast, CRF 24, 10-bit | 0.988 | 0.974 | yes |
| SVT-AV1 preset 10, CRF 35, 10-bit | 1.003 | 1.016 | yes |
| ProRes 422 HQ (prores_ks) | 1.000 | 1.006 | yes |
| DNxHR HQ | 1.001 | 1.001 | yes |
| FFV1 lossless, 16 slices | 0.984 | 0.984 | yes |

**What the numbers show:**
- **FFV1** is the only case that is slower in both runs, by 1.6 %. It also writes by far the largest file (883 MB).
- **Everything else** is within the runner's noise.
- **Why the summary pages differ:** run 2's own summary page shows x265 at 1.16 because it used the median of the runs. Two of ffmpeg's three x265 encodes were slowed by other work on the runner (33.6 s and 28.6 s against 23.8 s), which moved the median. The script now scores the fastest run instead.
- **A/B against `main`** (no engine changes): 0.99–1.03.

## GPU decoding in Transcode (desktop PC)

**Setup:**
- **Sources:** 15 s of 3840×2160 at 60 fps, about 62 Mb/s: one HEVC Main 10, one H.264 Main (8-bit).
- **Scenes:** x264 `veryfast` at 4K, NVENC HEVC at 4K, and NVENC HEVC scaled to 1080p.
- **Method:** `reflekt-cli transcode` with `REFLEKT_HWDEC=0` (processor) or `1` (GPU), four runs each. The table gives medians: wall time, then the process's CPU time, both in seconds.
- **Device:** Reflekt tries NVDEC first and D3D11VA second. NVDEC ran here (the log says "decodes on the GPU (cuda)").

| Source → scene | Processor decoding | GPU decoding |
|---|---|---|
| HEVC 10-bit → x264 4K | 12.83 s / 180.6 CPU-s | 11.37 s / 136.5 CPU-s |
| HEVC 10-bit → NVENC 4K | 9.54 / 66.8 | 9.73 / 9.2 |
| HEVC 10-bit → NVENC 1080p | 6.74 / 63.9 | 5.50 / 28.4 |
| H.264 → x264 4K | 10.03 / 135.4 | 10.24 / 116.8 |
| H.264 → NVENC 4K | 9.93 / 47.6 | 10.53 / 21.2 |
| H.264 → NVENC 1080p | 4.88 / 45.2 | 6.27 / 14.5 |

Decoding alone with the ffmpeg command line (`-f null`), the same sources:

| Source | Processor | NVDEC | D3D11VA |
|---|---|---|---|
| HEVC 10-bit | 4.6 s | 4.6 s | 6.0 s |
| H.264 | 2.7 s | 4.5 s | 4.9 s |

**What the numbers show:**
- **HEVC:** the GPU is as fast or faster (−11 %, +2 %, −18 % wall time) and takes 24–86 % of the work off the processor. With NVENC at 4K the processor has almost nothing left to do: 9.2 CPU-seconds instead of 66.8.
- **H.264:** the GPU still saves processor time (14–68 %), but the job takes longer: 28 % longer for the 1080p NVENC job. The processor decodes H.264 almost twice as fast as the GPU here.
- **So:** Transcode decodes HEVC on the GPU by default. Settings → **Decode video on the GPU** → **Always** adds H.264, AV1 and VP9, for when the processor is needed for other work; **Never** turns it off.
- **D3D12VA** failed on the HEVC 10-bit source ("Error parsing NAL unit") in this FFmpeg build, so Reflekt doesn't use it.
- **Same pictures:** a core test decodes H.264 and HEVC 10-bit both ways into FFV1 and checks that the frames are identical.

## Frame formats from Premiere: Reflekt's work per frame

**Setup:** `reflekt-cli encode --static-source --null` into rawvideo, so only Reflekt's handling counts. The table gives milliseconds per frame as Xeon / EPYC.

**Columns:**
- **push** is time on Premiere's thread. Premiere waits for it before rendering the next frame.
- **filter** is Reflekt's filter thread, which runs alongside.

| Format from Premiere | 1080p push | 1080p filter | 4K push | 4K filter |
|---|---|---|---|---|
| 8-bit 4:2:0 planar (copy) | 0.54 / 0.22 | 0.02 / 0.01 | 2.59 / 1.32 | 0.07 / 0.02 |
| VUYA 8-bit → 4:2:0 (Reflekt's SIMD converter) | 2.50 / 1.44 | 0.01 / 0.00 | 11.37 / 6.72 | 0.06 / 0.03 |
| BGRA 8-bit → 4:2:0 (swscale) | 1.24 / 0.48 | 3.16 / 1.80 | 5.93 / 2.86 | 14.09 / 7.39 |
| P010 (copy) | 1.21 / 0.51 | 0.02 / 0.01 | 5.34 / 2.69 | 0.12 / 0.04 |
| VUYA float → 10-bit 4:2:0 | 3.93 / 2.72 | 2.96 / 2.27 | 22.32 / 11.62 | 12.36 / 9.07 |
| BGRA 16-bit PQ → 10-bit 4:2:0 | 2.59 / 1.19 | 6.58 / 3.83 | 13.30 / 5.70 | 27.10 / 15.60 |
| BGRA float PQ → 10-bit 4:2:0 | 4.70 / 2.72 | 5.10 / 3.18 | 23.33 / 12.71 | 21.79 / 13.72 |

**What the numbers show:**
- **SDR paths:** the formats the plug-in asks for first are plain copies, under 0.6 ms per 1080p frame. Those are planar 4:2:0 for 8-bit and P010 for 10-bit. Their fallbacks cost 2–7 times more on Premiere's thread.
- **HDR paths:**
  - On Premiere's thread, 16-bit BGRA costs half of float.
  - On the filter thread, 16-bit costs 15–30 % more.
  - In total, 16-bit is still cheaper: 40.4 against 45.1 ms per 4K frame on the Xeon, and 21.3 against 26.4 ms on the EPYC.
  - After the comparison in Media Encoder below, 16-bit is the plug-in's default. `REFLEKT_PR_HDR16=0` asks for float frames ([render.cpp](../plugin/src/render.cpp)).

## HDR frames in Media Encoder: 16-bit against float (desktop PC)

**Setup:**
- **Source:** 5 s of 1080p30 HEVC Main 10, PQ and BT.2020: a moving test pattern over a black-to-white gradient that runs up to near the PQ peak.
- **Export:** Media Encoder 2027 through Reflekt, into lossless FFV1 at 12-bit 4:4:4, so nothing is lost after Reflekt.
- **Two runs:** float frames (`REFLEKT_PR_HDR16=0`), then 16-bit frames. The plug-in's log confirms each: "BGRA float frames" and "BGRA 16 frames".

| | Float frames | 16-bit frames |
|---|---|---|
| Export time, 150 frames, with Premiere's rendering | 3.41 s | 2.30 s |
| Frames per second (Reflekt's count) | 44.3 | 65.5 |
| PSNR against the source, at 10-bit 4:2:0 | 31.197 dB | 31.197 dB |

**What the numbers show:**
- **The same picture:** no sample of the 16-bit export differs from the float one by more than one 12-bit code value. 2 % of the luma samples and 0.1–0.2 % of the chroma samples differ by one. PSNR between the two exports: 89.3 dB for luma, 100.3 and 101.0 for chroma.
- **In an HDR10 file** (10-bit 4:2:0), 0.6 % of the samples differ, all by one code value.
- **Nothing clipped:** both exports reach 10-bit code value 941, and where the source is brightest they agree exactly (936.34 on average).
- **Against the source,** both exports score the same to within 0.0004 dB, so the frame depth adds no error of its own.
- **Faster:** 48 % more frames per second, from one run each. Premiere's own rendering is in the time.

## Size limit ("fit in N MB")

**Setup:** 10 s of 1080p60 with grain, AAC 128k, one single-pass encode per row. Grain never lets an encoder coast under its budget. MB means 1,000,000 bytes.

| Encoder | Target | File | File ÷ target | PSNR-Y |
|---|---|---|---|---|
| libx264 medium | 3 MB | 2.839 MB | 94.6 % | 35.90 |
| libx264 medium | 10 MB | 9.509 MB | 95.1 % | 37.90 |
| libx265 fast, 10-bit | 3 MB | 2.865 MB | 95.5 % | 35.98 |
| libx265 fast, 10-bit | 10 MB | 9.614 MB | 96.1 % | 38.20 |
| SVT-AV1 preset 10, 10-bit (before) | 3 MB | 2.152 MB | 71.7 % | 36.47 |
| SVT-AV1 preset 10, 10-bit (before) | 10 MB | 6.860 MB | 68.6 % | 37.59 |
| SVT-AV1 preset 10, 10-bit (now) | 3 MB | 2.742 MB | 91.4 % | 36.59 |
| SVT-AV1 preset 10, 10-bit (now) | 10 MB | 9.231 MB | 92.3 % | 37.69 |

### Two passes in Transcode (desktop PC)

**Setup:** the core test's source: 10 s of 640×360 at 30 fps with heavy grain, no audio. x264 and x265 at `ultrafast`, a 2 MB limit.

| Encoder | Passes | File | File ÷ limit |
|---|---|---|---|
| libx264 | 2 | 1.932 MB | 96.6 % |
| libx265 | 2 | 1.906 MB | 95.3 % |
| libx264 | 1 | 1.860 MB | 93.0 % |

- **Why it lands closer:** the first pass measures the whole clip, so the second can aim 2 % under the limit instead of 5 %. The first pass writes no file; its statistics go to a temporary folder that is removed afterwards.
- **In a real job,** a Transcode export with a 3 MB limit spent 99.5 % of its planned video bitrate.
- **Where it applies:** x264 and x265 in Reflekt Transcode. Premiere's frames arrive once, so Premiere exports stay one pass, and so does Scene Test. `"twoPass": false` in a scene keeps one pass.

**How the budget is split:**
- **Margin:** one pass aims the bitrate 5 % under the limit, two passes 2 %, with 32 KB for the container's headers.
- **Audio:** what the audio takes is subtracted.
- **Accuracy:** x264 and x265 hit the planned bitrate almost exactly, so the 5 % margin is what keeps them under.
- **SVT-AV1:** its one-pass VBR mode lets the rate sag, so Reflekt sets `undershoot-pct=0` for it unless the scene passes `svtav1-params` of its own.

## Audio path: CPU time per minute of sound

**Setup:**
- **Source:** the Sintel trailer soundtrack (52 s, 48 kHz stereo FLAC) beside a 320×180 FFV1 video. Both sides encode the video alike.
- **Measure:** process CPU time, median of 3 runs, on the EPYC.

| | Reflekt (this branch) | Reflekt (`main`) | ffmpeg |
|---|---|---|---|
| Video only | 3.12 | 3.37 | 3.35 |
| + AAC 320k `twoloop` | 4.87 | 4.72 | 4.67 |
| + AAC 320k `fast` | 4.18 | 4.06 | 3.97 |

**What the numbers show:**
- **Whole job:** Reflekt is within 5 % of ffmpeg with audio.
- **The AAC encoder alone** (each row minus video only): 1.3–1.8 CPU-s per minute with `twoloop`, 0.6–1.1 with `fast`.

**Correction to M5:** the M5 report put the remaining H.264 NVENC gap in Media Encoder on FFmpeg's AAC encoder, at "10–11 CPU-seconds in a 12-second export". That can't be the encoder:
- It costs a sixth of that.
- It runs on Reflekt's audio worker, not the plug-in's audio thread.
- The plug-in's own comment measures Premiere's audio render at about 32 ms per quarter second, which is 7.7 s per minute of sound.

The gap is Premiere's audio render. Switching coders would save under a second per minute of audio, on a thread that isn't the one Premiere waits for.

## AAC coder: `twoloop` against `fast`

**Setup:**
- **FFmpeg's native AAC encoder:** stereo, 48 kHz, on GitHub's Linux runner.
- **CPU:** best of 3 encodes of 60 s of film sound and music.
- **Quality:** ViSQOL v3 in audio mode (MOS-LQO, 4.75 at most). It is scored over six 12-second excerpts from the Sintel trailer and Big Buck Bunny soundtracks (CC BY 3.0, Blender Foundation).
- **Two runs agreed:** the quality scores were identical, and CPU time differed by about 13 %, from different runner hardware.

| Bitrate | `twoloop` CPU-s/min | `fast` CPU-s/min | `twoloop` MOS (mean / worst) | `fast` MOS (mean / worst) |
|---|---|---|---|---|
| 320k | 1.67 | 0.94 | 4.710 / 4.694 | 4.416 / 4.172 |
| 256k | 1.30 | 0.77 | 4.692 / 4.675 | 4.362 / 4.165 |
| 192k | 1.40 | 0.67 | 4.528 / 4.494 | 4.306 / 4.113 |
| 160k | 1.30 | 0.67 | 4.458 / 4.363 | 4.161 / 3.789 |
| 128k | 1.23 | 0.62 | 4.300 / 3.993 | 4.021 / 3.695 |
| 96k | 1.30 | 0.58 | 4.026 / 3.659 | 3.730 / 3.221 |

**Decision:** the presets keep `twoloop`. FFmpeg's documentation still calls `fast` better at high bitrates, but that note predates 2021, when `twoloop` became the default again for sounding better.

**Bitrates:** 256k scores almost the same as 320k (4.69 against 4.71), if a preset ever wants to save 64 kb/s.

## Recommendations

### Done in December 2026

1. **16-bit HDR frames from Premiere by default,** after the [comparison in Media Encoder](#hdr-frames-in-media-encoder-16-bit-against-float-desktop-pc). `REFLEKT_PR_HDR16=0` asks for float frames again.
2. **Two passes for size limits in Transcode,** with x264 and x265 ([results](#two-passes-in-transcode-desktop-pc)). Premiere exports stay one pass.
3. **GPU decoding in Transcode:** NVDEC, or D3D11VA where there is none. HEVC by default; **Always** adds H.264, AV1 and VP9 ([measurements](#gpu-decoding-in-transcode-desktop-pc)).
4. **Loudness in Quick mode:** YouTube (−14 LUFS), podcast (−16) or TV (−23, EBU R128).
5. **The core builds on Linux.** CI builds it and its tests with Clang on Ubuntu and runs them under ThreadSanitizer, and under AddressSanitizer with leak checking.
   - Tests of Windows-only behaviour (drive letters, long paths, DLL loading, Media Foundation, post-process commands) run on Windows only.
   - Post-process commands don't run on Linux: their quoting follows Windows rules.
   - FFmpeg's libraries aren't instrumented, so the sanitizers check Reflekt's code; what FFmpeg does on its own threads is left out ([tests/sanitizers](../tests/sanitizers)).
6. **Removed** the two handoff notes from October and November. Git keeps them.

### Still worth looking into

- **NVENC jobs at 4K in Transcode (profiled December 12).** The test was 15 s of H.264 4K60 (testsrc2, 62 Mb/s) → NVENC HEVC p4, 12 Mb/s, scaled to 1080p.
  - Setup: an i5-14600KF and an RTX 3080 Ti, with FFmpeg 8.1.3 for both tools (Reflekt's own `ffmpeg.exe`). Figures are medians of 7 alternating rounds on an idle GPU.
  - The ffmpeg command matches the scene's filtergraph exactly: `scale=w=1920:h=1080:threads=14,scale=threads=14:in_color_matrix=bt709:out_color_matrix=bt709:out_range=tv,format=pix_fmts=p010le`.

  | Decoding | Reflekt before | Reflekt after | ffmpeg |
  |---|---|---|---|
  | Processor (Transcode's default for H.264) | 4.15 s | 4.15 s | 4.13 s |
  | GPU (`REFLEKT_HWDEC=1`, `-hwaccel cuda`) | 5.51 s | 5.29 s | 4.92 s |

  - **The earlier 4.9 s against 3.8 s wasn't like for like.** The scene encodes Main 10 (`p010le`) from an 8-bit source, and the yuv420p → p010le pass costs both tools about 0.6 s on this clip. Folding it into the 4K → 1080p scale isn't faster (5.0 s against 4.9 s). Without NVENC, the decode and filter work takes 4.84 s in Reflekt and 4.97 s in ffmpeg, at the same processor time (about 45 s). The filter and encoder threads wait less than 0.1 ms per frame, so decoding sets the pace.
  - **With GPU decoding the gap was startup.** Frames flow at the same rate once they start (Reflekt's export runs at 204 fps), but the first frame came 0.44 s later than with processor decoding. Opening the file (stream probing decodes its first 4K frame) costs 0.19 s, and the GPU check opened it twice before the real pass. The check's trial decode now reads from the check's own opening, which saves 0.22 s.
  - **NVENC now shares the decoder's CUDA device,** as ffmpeg's encoders do, instead of creating a second CUDA context. On an idle GPU that is worth only 0.03 s (5.32 → 5.29 s), and the bitstream is identical. With another program loading the GPU (about 94 %), it looked much larger: Reflekt with two contexts took about 30 s where ffmpeg with one took about 6 s. Those runs swung too widely (5–35 s) to put a number on it. `REFLEKT_NO_SHARED_CUDA=1` turns the sharing off.
  - **Left over (0.37 s with GPU decoding):** the check's opening (0.19 s) and its trial decoder, a second NVDEC session.
    - Both could go if the real pass assumed the download format from the stream (NV12 or P010). A GPU that then refuses the stream would fall back to the processor through a per-frame conversion.
    - H.264 decodes faster on the processor here anyway (4.15 against 5.29 s), so this only matters for HEVC sources and for **Always**.
- **AV1 and VP9 sources** weren't measured with GPU decoding. They decode on the GPU only with **Always**.
