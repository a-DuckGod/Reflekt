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
