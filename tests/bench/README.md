# Benchmarks

| Script | Runs on | Measures |
|---|---|---|
| [ci_bench.py](ci_bench.py) | GitHub Actions ([bench.yml](../../.github/workflows/bench.yml)) or any PC | **engine**: Reflekt's transcode engine against the ffmpeg command line with the same CPU encoder (x264, x265, SVT-AV1, ProRes, DNxHR, FFV1): speed ratio, size, PSNR-Y. **formats**: Reflekt's own work per frame for each frame format Premiere hands over (copy, SIMD conversion, swscale), at 1080p and 4K. **size**: how close the size limit (`targetSizeMB`) lands with x264, x265 and SVT-AV1. **audio**: CPU time of Reflekt's audio path against the ffmpeg command line on a real soundtrack, AAC 320k with each coder. With `--base`, a second build measured in turns (A/B). |
| [ae_pixels_bench.cpp](ae_pixels_bench.cpp) | GitHub Actions ([bench.yml](../../.github/workflows/bench.yml), section `ae`) or any PC | **ae**: the After Effects output module's pixel conversion (AE's ARGB to the encoder's BGRA, at 8, 16 and 32 bits) against the plain version it replaced, in turns, at 1080p and 4K. Fails if the two give different bytes. |
| [aac_quality.py](aac_quality.py) | GitHub Actions (Linux job) or any PC | FFmpeg's AAC encoder, `twoloop` (default) against `fast`, at the presets' bitrates: CPU time per minute, real bitrate, ViSQOL audio quality on film sound and music. |
| [engine-bench.ps1](engine-bench.ps1) | A PC with an NVIDIA GPU | The M5 engine benchmark with NVENC (h264_nvenc, hevc_nvenc) and x264, with VMAF. |
| [ame-vmaf.ps1](ame-vmaf.ps1) | A PC with Premiere / Media Encoder | Scores Media Encoder outputs against a lossless reference (M5). `-Files` picks other outputs than P1–P3 and R1–R3. |
| [make-bench-scenes.py](make-bench-scenes.py) | – | Writes the M5 benchmark scenes in [scenes/](scenes), and `bench-b5` for the 10-bit comparison at Premiere's settings. |
| [audio_diff.py](audio_diff.py) | Any PC | Compares two exports' audio a quarter second at a time: identical, or how far below the signal the difference is ([M5-followup](../../docs/M5-followup.md), step A). |
| [superwhite_check.py](superwhite_check.py) | Any PC | Makes a ProRes clip with luma bands at 64, 940, 1000 and 1019, and checks an export of it kept them ([M5-followup](../../docs/M5-followup.md), step B). |

## On GitHub

GitHub's runners have no GPU, so NVENC isn't measured there; Reflekt's own overhead (decode, filter graph, queues, threads, muxing, frame conversion) is.

- **Start a run:** Actions → *Reflekt benchmarks* → *Run workflow*. Or from a terminal: `gh workflow run bench.yml -f compare_ref=main`.
- **Compare a change:** push it to a branch named `bench/<anything>`. It is compared with `main` on the same runner, in turns. `[bench: size]` (or any list of sections) in the pushed commit's message runs only those.
- **Results:** the run's summary page shows the tables. The `bench-engine` and `bench-aac` artifacts hold `results.json` with every run.

Shared runners are noisy (4 vCPUs, other jobs on the host): trust the ratios between sides measured in turns, not absolute fps.

## Locally

```bash
python tests/bench/ci_bench.py --smoke
```

`--smoke` checks the script in a few seconds and measures nothing. Drop it for real numbers (about 15 minutes); `--base <other build>` adds an A/B.

The AAC test needs [visqol-jax](https://github.com/google/visqol/tree/master/jax) for its quality column:

```bash
pip install "visqol-jax @ git+https://github.com/google/visqol.git#subdirectory=jax"
```

```bash
python tests/bench/aac_quality.py --ffmpeg third_party/ffmpeg/bin/ffmpeg
```

Test material for the AAC and audio benchmarks: the Sintel trailer and Big Buck Bunny soundtracks, © Blender Foundation, CC BY 3.0 ([sintel.org](https://durian.blender.org), [bigbuckbunny.org](https://peach.blender.org)), downloaded from [media.xiph.org](https://media.xiph.org) when the benchmark runs.
