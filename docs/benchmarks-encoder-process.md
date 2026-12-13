# Encoding inside the host against the separate encoder process (December 2026)

**Decision (13 December 2026): x264 and x265 stay inside Premiere and Media Encoder, and Reflekt keeps shipping one
GPL build.** The rule was: move x264/x265 to a separate process only if every case comes out under 5% slower with
no quality loss. The output was identical in every checked case, but a real Media Encoder export of x264 ultrafast at
4K was 7 to 21% slower on a 14-core desktop (see [On a desktop PC](#on-a-desktop-pc-i5-14600kf-media-encoder-2027)),
so the split build described under [Licence options](#licence-options) is not being made. The out-of-process mode
stays an opt-in (`REFLEKT_PR_OUT_OF_PROCESS=1`) and the faster hand-over stays on its test branch.

## Licence options

Reflekt is GPL-3 and ships a GPL FFmpeg build, because the presets use libx264 and libx265, which are GPL. They run
inside Premiere's or Media Encoder's own process. Two ways were considered:

1. **Keep one GPL build** (today). FFmpeg with x264/x265 loads into the host process as before.
2. **Split build.** An LGPL FFmpeg (it has every other encoder the presets use; see below) inside the host, and
   x264/x265 only in `reflekt-encoder.exe`, a separate process that gets the frames from the plug-in.

Option 2 only makes sense if the separate process costs nothing noticeable, so it was timed first. It does cost
something in the case that matters (see the decision above), so option 1 stays.

Measured on GitHub's Windows runner (4 vCPUs, no GPU) with [tests/bench/oop_bench.py](https://github.com/a-DuckGod/Reflekt/blob/bench-oop/fast-handover/tests/bench/oop_bench.py) (on the branch `bench-oop/fast-handover`):
`reflekt-cli encode` against `reflekt-cli encode --out-of-process`, which drives `reflekt-encoder.exe` over the
plug-in's channels (a copy into shared memory and one round trip per push). Same scene, frames and settings on
both sides, taken in turns; output discarded on both sides. Workflow: [oop-bench.yml](https://github.com/a-DuckGod/Reflekt/blob/bench-oop/fast-handover/.github/workflows/oop-bench.yml).

## Real presets, 1080p60 moving picture, stereo audio

| Preset | Frames × runs | Inside | Separate process | Separate ÷ inside |
|---|---|---|---|---|
| H.264 x264 medium 20 Mb/s + AAC | 900 × 5 | 10.97 s | 11.04 s | 1.006 |
| YouTube 1080p60 AV1 (SVT-AV1) | 900 × 5 | 13.76 s | 14.13 s | 1.027 |
| YouTube 1080p60 HEVC, x265 (no NVIDIA) | 180 × 3 | 9.93 s | 9.55 s | 0.962 |
| Master ProRes 422 HQ + PCM | 600 × 3 | 37.07 s | 37.28 s | 1.006 |

Within the runner's noise. A first 240-frame AV1 run showed 1.22, with run times overlapping; the longer run above replaces it.

## Most frames per second the host can hand over (rawvideo, nothing encoded, same frame repeated)

| Frames from the host | Inside | Separate process | Extra time per frame |
|---|---|---|---|
| 1080p 8-bit 4:2:0 | 1463 fps | 1259 fps | 0.11 ms |
| 1080p 10-bit P010 | 709 fps | 584 fps | 0.30 ms |
| 4K 10-bit P010 | 157 fps | 118 fps | 2.1 ms |

Start-up of the encoder process: 0.06 to 0.25 s per export.

## What this means

- With a processor encoder (x264, x265, SVT-AV1, ProRes) the encoder sets the pace and the separate process costs nothing measurable.
- With a graphics-card encoder in Media Encoder, the host thread is closer to the limit (H.264 NVENC ran about 300 frames per second in M5), so the extra copy matters more, above all at 4K. The repeated frame here stays in the processor's cache; Premiere's freshly rendered frames don't, so the copy can cost about twice as much. Only a Media Encoder run on a PC with NVENC can settle this.

## LGPL FFmpeg 8.1 (BtbN win64 lgpl-shared)

Has every encoder the presets use except **libx264** and **libx265**: SVT-AV1, libaom, NVENC, AMF and Quick Sync (H.264, HEVC, AV1), ProRes, DNxHR, FFV1, AAC, MP3, FLAC, Opus, VP9.

## x264 and x265 at the settings where the hand-over costs the most

Same 4-vCPU Windows runner (four runners, each case's two sides on one machine), moving synthetic picture, no audio, output discarded, CRF 23 for ultrafast/superfast and 18 for medium, median of 5 alternating runs. "Float in" is the 16 bytes per pixel VUYA frame Premiere hands to 4:2:2 and 4:4:4 scenes; "P010 in" is what it hands to 10-bit 4:2:0.

| Encoder and preset | Size | Frames in → out | Inside | Separate process | Slower by |
|---|---|---|---|---|---|
| x264 ultrafast | 1080p | 8-bit 4:2:0 | 200 fps | 181 fps | 11% |
| x264 ultrafast | 1080p | P010 → 10-bit 4:2:0 | 148 fps | 135 fps | 10% |
| x264 ultrafast | 1080p | float → 10-bit 4:2:2 | 144 fps | 113 fps | 27% |
| x264 ultrafast | 1080p | float → 10-bit 4:4:4 | 92 fps | 76 fps | 22% |
| x264 ultrafast | 4K | 8-bit 4:2:0 | 47.6 fps | 43.6 fps | 9% |
| x264 ultrafast | 4K | P010 → 10-bit 4:2:0 | 36.8 fps | 33.3 fps | 11% (noisy) |
| x264 ultrafast | 4K | float → 10-bit 4:2:2 | 34.3 fps | 28.0 fps | 23% |
| x264 ultrafast | 4K | float → 10-bit 4:4:4 | 23.5 fps | 18.2 fps | 29% |
| x264 superfast | 1080p | 8-bit 4:2:0 | 125 fps | 140 fps | too noisy to read |
| x264 superfast | 4K | P010 → 10-bit 4:2:0 | 28.6 fps | 28.2 fps | 1% |
| x264 superfast | 4K | float → 10-bit 4:2:2 | 28.2 fps | 24.7 fps | 14% |
| x264 medium | 1080p | 8-bit 4:2:0 | 60.1 fps | 59.2 fps | 2% |
| x264 medium | 4K | P010 → 10-bit 4:2:0 | 11.9 fps | 11.7 fps | 2% |
| x264 medium | 4K | float → 10-bit 4:2:2 | 9.4 fps | 8.7 fps | 8% |
| x265 ultrafast | 1080p | P010 → 10-bit 4:2:0 | 100 fps | 96 fps | 4% |
| x265 ultrafast | 1080p | float → 10-bit 4:2:2 | 52.3 fps | 49.4 fps | 6% |
| x265 ultrafast | 1080p | float → 10-bit 4:4:4 | 43.8 fps | 41.6 fps | 6% |
| x265 ultrafast | 4K | P010 → 10-bit 4:2:0 | 16.7 fps | 16.3 fps | 3% |
| x265 ultrafast | 4K | float → 10-bit 4:2:2 | 20.1 fps | 18.8 fps | 7% |
| x265 ultrafast | 4K | float → 10-bit 4:4:4 | 11.9 fps | 11.3 fps | 6% |
| x265 medium | 1080p | P010 → 10-bit 4:2:0 | 25.2 fps | 24.7 fps | 2% |
| x265 medium | 4K | float → 10-bit 4:2:2 | 5.3 fps | 5.0 fps | 5% |

The extra time per frame follows the copy into shared memory: about 0.2 ms for 1080p 8-bit, 0.5 ms for 1080p P010, 1.6 to 2.8 ms for 1080p float, 2.5 ms for 4K P010 and 7 to 12 ms for 4K float. x265 hides much of it, because its own threads keep working while the host copies; x264 ultrafast finishes a frame so fast that the copy shows almost in full.

The float frames are the expensive case, as with ProRes in Media Encoder. Converting them to 16-bit (8 bytes per pixel) or straight to the output's planar layout (4 bytes per pixel for 10-bit 4:2:2) before the hand-over would cut that copy to a half or a quarter.

## The same cases with a faster hand-over (branch bench-oop/fast-handover)

What changed: the host writes each frame once into one of up to 16 shared-memory slots and goes on without waiting for a reply; float VUYA frames are converted to the core's 16-bit planar layout while they are copied (the same SIMD code the core uses), and the encoder process reads the slot in place and frees it when the core is done with it. Before timing, each case encodes 40 frames to a file inside the host twice and in the separate process once: in all 22 cases the separate process wrote the same bytes as the host, and x264/x265 repeated themselves exactly, so the comparison is meaningful. No quality is lost.

| Encoder and preset | Size | Frames in → out | Inside | Separate process | Slower by |
|---|---|---|---|---|---|
| x264 ultrafast | 1080p | 8-bit 4:2:0 | 259 fps | 221 fps | 17.5%; 1.5% with a cheap source |
| x264 ultrafast | 1080p | P010 → 10-bit 4:2:0 | 224 fps | 215 fps | 4.1%; 2.5% with a cheap source |
| x264 ultrafast | 1080p | float → 10-bit 4:2:2 | 96.0 fps | 99.1 fps | -3.1% |
| x264 ultrafast | 1080p | float → 10-bit 4:4:4 | 88.2 fps | 84.4 fps | 4.5% |
| x264 ultrafast | 4K | 8-bit 4:2:0 | 63.5 fps | 56.1 fps | 13.2%; 1.3% with a cheap source |
| x264 ultrafast | 4K | P010 → 10-bit 4:2:0 | 55.8 fps | 54.4 fps | 2.5%; 0.7% with a cheap source |
| x264 ultrafast | 4K | float → 10-bit 4:2:2 | 25.0 fps | 25.2 fps | -0.8% |
| x264 ultrafast | 4K | float → 10-bit 4:4:4 | 22.5 fps | 22.1 fps | 2.1% |
| x264 superfast | 1080p | 8-bit 4:2:0 | 189 fps | 185 fps | 2.2% |
| x264 superfast | 4K | P010 → 10-bit 4:2:0 | 35.4 fps | 35.6 fps | -0.5% |
| x264 superfast | 4K | float → 10-bit 4:2:2 | 20.7 fps | 20.4 fps | 1.5% |
| x264 medium | 1080p | 8-bit 4:2:0 | 58.7 fps | 58.3 fps | 0.8% |
| x264 medium | 4K | P010 → 10-bit 4:2:0 | 11.8 fps | 13.3 fps | -11.0% (noisy) |
| x264 medium | 4K | float → 10-bit 4:2:2 | 13.1 fps | 13.0 fps | 0.8% |
| x265 ultrafast | 1080p | P010 → 10-bit 4:2:0 | 62.5 fps | 62.4 fps | 0.2% |
| x265 ultrafast | 1080p | float → 10-bit 4:2:2 | 51.3 fps | 50.9 fps | 0.7% |
| x265 ultrafast | 1080p | float → 10-bit 4:4:4 | 52.0 fps | 52.2 fps | -0.5% |
| x265 ultrafast | 4K | P010 → 10-bit 4:2:0 | 26.1 fps | 25.4 fps | 2.5% |
| x265 ultrafast | 4K | float → 10-bit 4:2:2 | 13.4 fps | 13.4 fps | -0.2% |
| x265 ultrafast | 4K | float → 10-bit 4:4:4 | 11.6 fps | 11.7 fps | -0.7% |
| x265 medium | 1080p | P010 → 10-bit 4:2:0 | 27.7 fps | 27.6 fps | 0.5% |
| x265 medium | 4K | float → 10-bit 4:2:2 | 7.9 fps | 7.7 fps | 2.6% |

20 of the 22 cases are now under 5%, the float 4:2:2 and 4:4:4 ones included (22 to 29% before). The two that are not, x264 ultrafast with 8-bit 4:2:0 frames, are limited by the benchmark's own frame maker (one thread, about 95% of the run), not by the encoder. That thread does about 12% more CPU work for the same frames when the encoder runs as a separate process on the 4-vCPU runner (its own CPU time rises from 14.8 s to 16.6 s at 1080p), so the cause is the two processes sharing four cores, not the hand-over. More or fewer slots, copying out of the slot, and below- or above-normal priority for the encoder process change nothing. With the frames rendered up front and cycled (`--source-ring 60`), so that the encoder is the limit, the separate process is 1.5% slower at 1080p and 1.3% at 4K.

Runs: d8aafcf (table), afe4356 (slots and copying), 7327761 (priority, CPU time), 3dcbfeb (cheap source).

What this means for Premiere: when the encoder is the slow part, the separate process costs 0 to 3%. When Premiere's own rendering is the slow part and the machine has few cores, the rendering can lose up to about 12 to 17% to sharing the cores with a second process, as the frame maker does here. That case was not measured on a desktop with more cores.

## On a desktop PC (i5-14600KF, Media Encoder 2027)

Run on 13 December 2026 from `dd4e2cc` on the developer's PC: Intel i5-14600KF (14 cores, 20 threads), 32 GB,
RTX 3080 Ti, Windows 11, High performance power plan. In every case checked, the separate process wrote the same
bytes as the host, and x264/x265 repeated themselves exactly.

The test tool, median of 5 alternating runs:

| Case | Inside | Separate process | Slower by |
|---|---|---|---|
| x264 ultrafast, 1080p, 8-bit 4:2:0 | 274.0 fps | 255.8 fps | 7.1% |
| x264 ultrafast, 1080p, P010 → 10-bit 4:2:0 | 174.7 fps | 172.2 fps | 1.5% |
| x264 ultrafast, 1080p, float → 10-bit 4:2:2 | 116.7 fps | 112.9 fps | 3.4% |
| x264 ultrafast, 4K, 8-bit 4:2:0 | 95.3 fps | 93.0 fps | 2.5% |
| x264 medium, 1080p, 8-bit 4:2:0 | 173.4 fps | 164.8 fps | 5.2% |
| x265 ultrafast, 1080p, P010 → 10-bit 4:2:0 | 143.5 fps | 139.0 fps | 3.2% |
| x264 ultrafast, 1080p, 8-bit, frames rendered up front | 596.4 fps | 647.9 fps | -8.0% |
| x264 ultrafast, 4K, 8-bit, frames rendered up front | 187.5 fps | 178.2 fps | 5.2% |

Single runs on this PC spread by up to a third (8.1 to 12.2 s for the same case), so differences of a few percent
here are within the noise.

A real Media Encoder export with the scene "x264 ultrafast, CRF 23, 8-bit 4:2:0, MKV, video only", three rounds of
each mode, alternating, with Media Encoder restarted after each switch. Times are Reflekt's own "export finished"
lines, which include Premiere's rendering:

| Source | Inside | Separate process | Separate ÷ inside |
|---|---|---|---|
| 1080p60 Premiere sequence, 3600 frames | 14.94, 13.75, 13.54 s (avg 14.07) | 13.53, 13.41, 14.83 s (avg 13.92) | 1.1% faster |
| 4K60 ProRes LT clip, 1800 frames | 37.31, 35.64, 35.89 s (avg 36.28) | 39.73, 38.32, 53.31 s (avg 43.79) | 20.7% slower; 7.0% over the first two rounds, 7.6% without the 53 s run |

At 4K the host process already used 10 to 11 cores on average while encoding inside (decoding ProRes, converting
and encoding), so a second process competes with Premiere for the cores, as on the 4-vCPU runner. At 1080p the
machine had cores to spare and the separate process cost nothing.

