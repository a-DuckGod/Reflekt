# Reflekt

FFmpeg-based exporter for Adobe Premiere Pro / Media Encoder, with the Reflekt Studio scene editor and the Reflekt Transcode batch tool. Licence: GPL-3 (see [docs/M0-plan.md §9](docs/M0-plan.md)).

**Status: M4 done: network outputs, post-processing, Reflekt Transcode, Inno Setup installer and signed auto-updates. Still to test by hand: the installer's exporter step with Premiere closed, and a real update from your server** — see [docs/M4-report.md](docs/M4-report.md). Earlier: [M3](docs/M3-report.md) (Studio, hand-tested in [M3-hand-test-results](docs/M3-hand-test-results.md)), [M2](docs/M2-report.md) (plug-in, tested in real Premiere Pro 26.5 and Media Encoder), [M1](docs/M1-report.md) (core). Licence: GPL-3 ([LICENSE](LICENSE), [NOTICE.md](NOTICE.md)).

## Layout
| Path | What |
|---|---|
| [include/reflekt/reflekt.h](include/reflekt/reflekt.h) | Stable C ABI of the core |
| [core/](core) | `reflekt_core.dll`: scenes, validation, probing, export engine, store, logging |
| [plugin/](plugin) | `Reflekt.prm` exporter for Premiere Pro / Media Encoder |
| [studio/](studio) | Reflekt Studio scene editor (Qt 6.8 Quick): Quick/Advanced modes, inspectors, Scene Test, library, Compare, EN/TR; also the shared backend (core access, updater) |
| [transcode/](transcode) | Reflekt Transcode: batch queue and watch folders, same scenes and engine as the exporter |
| [ui/](ui) | `Reflekt.Ui` QML module shared by both apps |
| [installer/](installer) · [scripts/release/](scripts/release) | Inno Setup installer; update signing and publishing ([docs/updates.md](docs/updates.md)) |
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

The first installs the built plug-in and Reflekt Studio (close Premiere/AME/Studio first). The second runs the real `Reflekt.prm` against a mock Premiere host.

## Installer and updates

```bash
scripts\build-installer.ps1
```

This stages the build and creates `build\installer\Reflekt-<version>-setup.exe` with Inno Setup 6 (`winget install JRSoftware.InnoSetup`). For signed auto-updates (key, hosting, publishing) see [docs/updates.md](docs/updates.md).

## Reflekt Studio
Studio builds when Qt 6.8 is in `third_party/qt/6.8.3/msvc2022_64` (or pass `-DREFLEKT_QT_DIR=...`); `windeployqt` puts the Qt runtime next to it.

```bash
build\bin\ReflektStudio.exe
```

```bash
build\bin\ReflektStudio.exe --scene 6f1c2b0e-3a4d-4c1e-9b7a-2d5e8f9a0b11 --page graph
```

```bash
build\bin\ReflektStudio.exe --self-test build\shots
```

The last one renders 13 screens to PNG and exits with the number of Qt/QML warnings. Set `REFLEKT_STORE_DIR` to point any of these at a scratch scene store. Translations live in [studio/i18n](studio/i18n); after changing UI text run `cmake --build build --target update_translations`.