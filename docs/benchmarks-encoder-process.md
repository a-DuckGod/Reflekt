# Encoding inside the host against the separate encoder process (December 2026)

Measured on GitHub's Windows runner (4 vCPUs, no GPU) with [tests/bench/oop_bench.py](../tests/bench/oop_bench.py):
`reflekt-cli encode` against `reflekt-cli encode --out-of-process`, which drives `reflekt-encoder.exe` over the
plug-in's channels (a copy into shared memory and one round trip per push). Same scene, frames and settings on
both sides, taken in turns; output discarded on both sides. Workflow: [oop-bench.yml](../.github/workflows/oop-bench.yml).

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
