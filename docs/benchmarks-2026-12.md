# Benchmarks on GitHub Actions — December 2026

Measured on GitHub's hosted runners, not on a desktop PC:
- **Windows jobs:** Windows Server 2025 with 4 vCPUs. Run 1 got an Intel Xeon Platinum 8573C and run 2 an AMD EPYC 9V45.
- **AAC test:** Ubuntu with 4 vCPUs.
- **No GPU** on either, so NVENC isn't measured. Reflekt's own overhead is.

FFmpeg is 8.1.4 (BtbN GPL builds). The scripts and how to rerun them are in [tests/bench](../tests/bench/README.md). Every number below is in the runs' `bench-engine` and `bench-aac` artifacts, which are kept for 90 days:
- [run 1](https://github.com/a-DuckGod/Reflekt/actions/runs/48804693086): engine, formats and AAC;
- [run 2](https://github.com/a-DuckGod/Reflekt/actions/runs/48809065728): everything, plus an A/B against `main`;
- [run 3](https://github.com/a-DuckGod/Reflekt/actions/runs/48815880588): the size limit after the SVT-AV1 fix.

## In short

- **Engine: no measurable overhead.** Reflekt's transcode engine runs at the ffmpeg command line's speed (within 1–2.6 %) for x264, x265, SVT-AV1, ProRes, DNxHR and FFV1. It writes the same files: same size, same PSNR-Y.
- **AAC: keep `twoloop`, FFmpeg's default.** `fast` saves 41–56 % of the encoder's CPU but scores 0.2–0.3 lower (ViSQOL MOS) at every bitrate. `fast` at 320k sounds about like `twoloop` at 160k.
- **Audio in Premiere: the encoder isn't the bottleneck M5 took it for.**
  - Reflekt's audio path costs what ffmpeg's does: 1.3–1.8 CPU-seconds per minute of sound for AAC 320k.
  - That work runs on Reflekt's worker thread, not the plug-in's audio thread.
  - So the 10–11 s M5 saw on that thread is mostly Premiere's own audio render: about 7.7 s per minute of sound, measured by the plug-in.
- **HDR frames: 16-bit beats float.** With 16-bit BGRA (`REFLEKT_PR_HDR16=1`) Reflekt does half the work on Premiere's thread at 4K: 12.7 → 5.7 ms per frame on the EPYC, 23.3 → 13.3 ms on the Xeon. The total also drops. Worth one comparison in Premiere, then making it the default.
- **Size limit (new): never over the target.**
  - x264 and x265 land at 95–96 % of the target.
  - SVT-AV1 used only 69–72 % of the budget. With `undershoot-pct=0`, which Reflekt now sets, it uses 91–92 % (run 3), still under.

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
  - The plug-in keeps float as the default until Premiere's colour-managed 16-bit output has been compared by hand ([render.cpp](../plugin/src/render.cpp)).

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

**How the budget is split:**
- **Margin:** the bitrate is aimed 5 % under the limit, with 32 KB for the container's headers.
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

### Worth adding

1. **16-bit HDR frames from Premiere by default.**
   - Export one HDR clip twice in Premiere: once as is, and once with `REFLEKT_PR_HDR16=1`.
   - If the pictures match, flip the default. That halves Reflekt's work on Premiere's thread at 4K.
2. **Two-pass encoding for size limits in Transcode.**
   - Transcode reads a file, so it can run x264 and x265 twice and land within 1–2 % of the target.
   - Premiere's frames arrive once, so Premiere exports stay one-pass.
3. **Hardware decoding in Transcode** (D3D11VA or NVDEC) for H.264, HEVC and AV1 sources. Today every source decodes on the CPU.
4. **"Even out loudness" in Quick mode.**
   - Graph mode's filter template already has `loudnorm` at −14 LUFS.
   - Quick mode could offer it as a toggle: YouTube −14, podcasts −16.
5. **A Linux build of the core** for ThreadSanitizer and LeakSanitizer in CI. These catch data races and leaks that the AddressSanitizer job can't. Only a handful of the core's files include `windows.h`.

### Worth removing

- **[CODEX-HANDOFF-2026-10-18.md](CODEX-HANDOFF-2026-10-18.md) and [HANDOFF-2026-11-16.md](HANDOFF-2026-11-16.md):**
  - These are working notes from earlier sessions. Nothing links to them.
  - They describe worktree states that are long gone.
  - The repository is public, and git keeps them.
