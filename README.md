# Reflekt

FFmpeg-based exporter for Adobe Premiere Pro / Media Encoder, with the Reflekt Studio scene editor and the Reflekt Transcode batch tool. Licence: GPL-3 (see [docs/M0-plan.md §9](docs/M0-plan.md)).

**Status: M2 (Premiere/AME plug-in) done: tested in real Premiere Pro 26.5 and Media Encoder; HDR export not yet tested in Premiere** — see [docs/M2-report.md](docs/M2-report.md) and [docs/M2-test-checklist.md](docs/M2-test-checklist.md). Core: [docs/M1-report.md](docs/M1-report.md).

## Layout
| Path | What |
|---|---|
| [include/reflekt/reflekt.h](include/reflekt/reflekt.h) | Stable C ABI of the core |
| [core/](core) | `reflekt_core.dll`: scenes, validation, probing, export engine, store, logging |
| [plugin/](plugin) | `Reflekt.prm` exporter for Premiere Pro / Media Encoder |
| [scripts/install-dev.ps1](scripts/install-dev.ps1) | Install/uninstall a dev build (UAC) |
| [cli/](cli) | `reflekt-cli` test harness, synthetic sources |
| [tests/](tests) | doctest unit + end-to-end tests (checked with ffprobe) |
| [schema/](schema) · [library/](library) | Scene schema v1 and built-in presets |
| [docs/](docs) | Plan, design spec, wireframes, milestone reports |
| [cmake/Product.cmake](cmake/Product.cmake) | Product naming in one place |
| `third_party/` | FFmpeg 8.1 GPL shared build, Qt 6.8.3, Premiere SDK 26.0 (not committed), nlohmann/json, doctest |

## Build (Windows x64)
Requirements: Visual Studio 2022 Build Tools (C++), plus the FFmpeg shared build in `third_party/ffmpeg`.

```bash
build.cmd
```

This configures and builds everything with Ninja (RelWithDebInfo) into `build/`. To use a different FFmpeg build: `build.cmd -DREFLEKT_FFMPEG_DIR=D:/ffmpeg-8.1-shared`.

## Run
```bash
build\bin\reflekt-tests.exe
```

```bash
build\bin\reflekt-cli.exe hw
```

```bash
build\bin\reflekt-cli.exe encode library\youtube-1080p60-nvenc-hevc.json -o build\out\test.mp4 --frames 600 --chapters 3
```

`reflekt-cli --help` lists every option: pixel format, interlacing, colour tags, audio layout and tracks, null output, cancel, `--static-source` for benchmarks.

## Premiere / Media Encoder
```bash
scripts\install-dev.ps1
```

```bash
tests\prm_host\run.ps1
```

The first installs the built plug-in (close Premiere/AME first). The second runs the real `Reflekt.prm` against a mock Premiere host.