# M5 follow-up: the items M5 left open (December 2026)

M5 ([report](M5-report.md)) closed with five open items. This is where each one stands. The
work here was done on GitHub's runners and a Linux build, with no GPU and no Premiere, so
three items end in steps for the desktop PC (below).

| Item | Status |
|---|---|
| Clean re-run of the engine benchmark and the x264 check on an idle machine | **Done on Oct 28.** The M5 report's status line was out of date. Reflekt is within 3 % of the ffmpeg command line for h264_nvenc, hevc_nvenc and x264; the "x264 16 % slower" was noise ([M5](M5-report.md#engine-overhead-vs-the-ffmpeg-command-line)). GitHub's December runs agree for six CPU encoders ([benchmarks-2026-12](benchmarks-2026-12.md#engine-overhead-reflekt-against-the-ffmpeg-command-line)). Nothing in this change touches the engine, so there was nothing new to measure. |
| Audio after a cancelled export | **Reflekt's side ruled out by a test.** The cause is very likely Premiere's. One check in Media Encoder settles it (step A). |
| Super-whites above 940 | **SDR: proven in the core.** P010 and float VUYA frames keep luma 1000 and 1019 exactly, through the encoder's format conversion into a 10-bit file. **HDR: nothing to keep above white.** Premiere hands HDR over as RGB, where 1.0 is 10,000 nits, and values above 1.0 land at white. **Found and fixed on the way:** white from 16-bit or float RGB landed at 943, not 940 (see below). Premiere's own frames still need one check (step B). |
| 10-bit SDR against Premiere at matched settings | **Ready to run:** new bench scene `bench-b5` matches Premiere's HEVC Main10 VBR 40/60 (step C). Needs NVENC and Media Encoder. |
| H.264 NVENC gap (Reflekt 1.2–1.4× Premiere's time) | **Needs the PC.** The December measurements put the rest of the gap on Premiere's own audio render, not on Reflekt's code. Step D separates the two. |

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

## Steps for the desktop PC

Everything below uses the scripts in [tests/bench](../tests/bench/README.md) and Reflekt's own FFmpeg (`third_party\ffmpeg\bin\ffmpeg.exe`; set `FFMPEG` to it or pass `--ffmpeg`).

### A. Audio after a cancel (about 10 minutes)

1. In Media Encoder, queue the bench sequence with a Reflekt preset that has AAC, and export it once: `fresh.mp4`.
2. Start the same job, cancel it partway, then export it again: `after-cancel.mp4`.
3. Run `python tests\bench\audio_diff.py fresh.mp4 after-cancel.mp4`. It prints each quarter second as identical, or how far below the signal the difference is.
4. Quit Media Encoder, set `REFLEKT_PR_SERIAL_AUDIO=1` (audio fetched in the push loop, no audio thread), and repeat steps 1–3.

**Reading it:** if the first quarter second still differs with serial audio, the state is Premiere's: Reflekt asks for the same samples either way and keeps nothing between jobs. If it only differs with the audio thread, the order of Premiere's first audio and video calls matters, and that is worth a closer look in `render.cpp`.

### B. Super-whites through Premiere (about 10 minutes)

1. `python tests\bench\superwhite_check.py make superwhite-bands.mov` writes a 5-second 1080p60 ProRes 422 HQ clip with the four bands.
2. Put it on a 1080p60 sequence with nothing on top, and export it with a 10-bit SDR Reflekt preset (the P010 path): `p010.mp4`.
3. Quit Media Encoder, set `REFLEKT_PR_VUYA=1` (skips P010, so float VUYA), and export again: `vuya.mp4`.
4. `python tests\bench\superwhite_check.py check p010.mp4`, then the same for `vuya.mp4`. Each band should say "kept".

If 1000 and 1019 come back at 940 on both, Premiere clips before handing the frames over, and there is nothing Reflekt can do about it.

### C. 10-bit SDR against Premiere at matched settings

1. `python tests\bench\make-bench-scenes.py` writes `bench-b5` ("Benchmark · HEVC NVENC 10-bit 40 Mb/s"): hevc_nvenc, p010le, Main10, VBR 40 Mb/s with 60 max, preset p5, no B-frames, GOP 60, AAC 320k. Install it into the store like the other bench scenes.
2. Queue the 1080p60 bench sequence twice in Media Encoder on an idle PC: once with `bench-b5`, once with Premiere's HEVC, Hardware Encoding, Main10, VBR 1-pass, target 40, maximum 60.
3. Name the outputs `P5.mp4` (Premiere) and `R5.mp4` (Reflekt) in the bench folder and note both times, cold and warm, as in M5's tables.
4. `tests\bench\ame-vmaf.ps1 -Files P5,R5` scores both against the FFV1 reference `R4.mkv`. That reference is 8-bit, so the scores compare the two exports with each other, not with the 10-bit source.

### D. The H.264 NVENC gap

The December measurements suggest the remaining 1.2–1.4× is Premiere's audio render (about 7.7 s per minute of sound), not Reflekt's encoder. To confirm, on an idle PC, with `bench-b1` against Premiere's H.264 hardware export:
1. Default settings, audio on.
2. Audio off in both exports.
3. Audio on, `REFLEKT_PR_SERIAL_AUDIO=1`.

Each Reflekt export logs a "push loop timing" line and the audio thread's time. If 2 matches Premiere and 1 and 3 don't, the gap is audio. Then the open question is why Premiere's own export doesn't pay that cost, and the log lines show where the time goes.
