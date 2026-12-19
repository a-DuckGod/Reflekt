# Reflekt for developers

How Reflekt is built, tested and released, and where the project stands. For what Reflekt does and how to install it, see the [README](../README.md).

## Where the project stands

Licence: GPL-3 (see [M0-plan §9](M0-plan.md#9-decisions-recorded-2026-10-17)).

**Status: M5 done.** In Media Encoder, on the same 1-minute 1080p60 Premiere sequence:
- **Quality:** the same as Premiere's built-in H.264/HEVC export. Every output scores VMAF 97.7–97.9 against Premiere's own frames kept losslessly.
- **Software H.264:** Reflekt is 24 % faster (53 s against 70 s).
- **HEVC NVENC:** within 10 % (21 s against 19 s).
- **H.264 NVENC:** 12–13 s against 10–11 s. With audio off Reflekt takes 10.4 s; the rest is FFmpeg's AAC encoder.
- **Engine overhead:** within 3 % of the ffmpeg command line with the same encoder settings.

Also done:
- leak checks: a 900-iteration soak and AddressSanitizer;
- an error-handling pass;
- a fix for colours that were clipped on the way through RGB;
- 10-bit SDR exports take P010 frames straight from Premiere.

See [docs/M5-report.md](M5-report.md).

Since M5:
- **Reflekt Studio:** Quick mode with a scene assistant that turns a plain-language description into a custom preset you can adjust before saving (offline rules, or free online models when allowed), a welcome screen, a Home page, a command palette and a frameless window.
- **File size limit ("fit in N MB"):** any video preset can set a largest file size. When the export starts, Reflekt sets the encoder's rate ceiling and buffer from the export's length, after the audio, 32 KB of headers and a 1.5 % container margin, so the whole file can't exceed it. Constant quality (cq, crf) stays on under the ceiling, so the file is never larger than the same preset without a limit; a constant QP (AMF, QSV, `qp`) becomes a bitrate encode. Reflekt checks the finished file, and Transcode encodes again with a smaller budget if an encoder broke its own ceiling. Discord presets fit its free 10 MB upload limit however long the clip. Set it in Quick mode's **More options → File size**, in the encoder panel (**Fit in (MB)**), or ask the assistant ("under 25 MB"). Reflekt Transcode encodes x264 and x265 twice for it (a measuring pass, then the real one) and lands within a few per cent of the limit; Premiere exports stay one pass.
- **GPU decoding in Reflekt Transcode:** HEVC sources decode on the graphics card (NVDEC or D3D11VA): as fast as a 14-core processor or faster, with a fraction of its work. Settings → **Decode video on the GPU** can add H.264, AV1 and VP9 (**Always**), which saves processor time but was slower for H.264, or turn it off ([measurements](benchmarks-2026-12.md#gpu-decoding-in-transcode-desktop-pc)).
- **HDR exports from Premiere:** PQ and HLG exports read 16-bit frames from Premiere instead of 32-bit float: half the data, the same picture to within one code value, and a 1080p export ran 48 % faster in Media Encoder ([comparison](benchmarks-2026-12.md#hdr-frames-in-media-encoder-16-bit-against-float-desktop-pc)). `REFLEKT_PR_HDR16=0` asks for float frames.
- **Presets for every PC:** the built-in graphics-card presets were made for NVIDIA (NVENC). On a PC without one, Reflekt makes the same codec with AMD AMF, Intel Quick Sync or the processor (x264, x265, SVT-AV1), with matching quality and speed settings. The codec and the file type never change. Studio's library shows which encoder a preset uses on your PC, and the export log says when one stands in for another. A node can turn this off with `"hardwareFallback": false`.
- **AV1 presets:** YouTube 1080p60 and 4K60 in AV1 10-bit, made with SVT-AV1 on the processor (any PC) or on the graphics card (NVIDIA RTX 40, AMD RX 7000, Intel Arc or newer; SVT-AV1 on other PCs).
- **Even out loudness:** Quick mode's **Loudness** row brings the sound to YouTube (−14 LUFS), podcast (−16) or TV (−23, EBU R128) loudness; the assistant understands "normalize the audio".
- **Streams at real-time pace:** a network output (RTMP, SRT, UDP, RTP, RIST, TCP) sends the video at its own pace, as a live encoder does, however fast Premiere renders it. Sent as fast as it was encoded, a 10 s export reached the server in about a second, and live servers took the stream as broken (MediaMTX kept about 5 s of it). The export then takes as long as the video, file outputs included; the network node's **Send at real-time pace** switch (`"realtime": false`) turns it off. http(s):// outputs, often uploads, aren't paced unless they ask. SRT waits up to 5 s for the end of the stream to go out before closing, instead of dropping it.
- **CI:** GitHub Actions builds everything on Windows and runs the core tests (sharded, plus an AddressSanitizer build; the streaming tests publish to a real RTMP/SRT server, [MediaMTX](../tests/streaming/mediamtx.py), and check what it received, including that a rendered export reaches it at real-time pace), the Studio and Transcode tests, Studio's self-test and the soak test. The core and its tests also build on Linux with Clang, where they run under ThreadSanitizer and AddressSanitizer with leak checking ([ci.yml](../.github/workflows/ci.yml)). A fuzz job there feeds the scene loader and the post-process command builder made-up inputs for a few minutes on every push ([tests/fuzz](../tests/fuzz/README.md)).
- **Benchmarks on GitHub:** engine overhead against the ffmpeg command line, Reflekt's per-frame work for each Premiere frame format, the size limit's accuracy, and the AAC encoder's speed and quality ([tests/bench](../tests/bench/README.md)). Results and recommendations: [benchmarks-2026-12](benchmarks-2026-12.md).
- **Encoding in a separate process:** `REFLEKT_PR_OUT_OF_PROCESS=1` makes the plug-in hand frames to `reflekt-encoder.exe` instead of encoding inside Premiere or Media Encoder. It was timed as the way to keep x264/x265 out of the host and ship an LGPL FFmpeg there; a 4K export in Media Encoder came out 7 to 21% slower, so x264/x265 stay inside and Reflekt keeps one GPL build ([measurements and decision](benchmarks-encoder-process.md)).

Earlier milestones:
- [M4](M4-report.md): network outputs, post-processing, Reflekt Transcode, installer, signed updates.
- [M3](M3-report.md): Studio, hand-tested in [M3-hand-test-results](M3-hand-test-results.md).
- [M2](M2-report.md): plug-in, tested in real Premiere Pro 26.5 and Media Encoder.
- [M1](M1-report.md): core.

Licence: GPL-3 ([LICENSE](../LICENSE), [NOTICE.md](../NOTICE.md)).

## Layout
| Path | What |
|---|---|
| [include/reflekt/reflekt.h](../include/reflekt/reflekt.h) | Stable C ABI of the core |
| [core/](../core) | `reflekt_core.dll`: scenes, validation, probing, export engine, store, logging |
| [plugin/](../plugin) | `Reflekt.prm` exporter for Premiere Pro / Media Encoder |
| [studio/](../studio) | Reflekt Studio scene editor (Qt 6.8 Quick): Quick/Advanced modes, inspectors, Scene Test, library, Compare, EN/TR; also the shared backend (core access, updater) |
| [transcode/](../transcode) | Reflekt Transcode: batch queue and watch folders, same scenes and engine as the exporter |
| [ui/](../ui) | `Reflekt.Ui` QML module shared by both apps |
| [installer/](../installer) · [scripts/release/](../scripts/release) | Inno Setup installer; update signing and publishing ([docs/updates.md](updates.md)) |
| [scripts/install-dev.ps1](../scripts/install-dev.ps1) | Install/uninstall a dev build (UAC) |
| [cli/](../cli) | `reflekt-cli` test harness, synthetic sources |
| [tests/](../tests) | doctest unit, end-to-end and failure tests (checked with ffprobe); `reflekt-soak` leak check; [tests/bench](../tests/bench) benchmarks |
| [schema/](../schema) · [library/](../library) | Scene schema v1 and built-in presets |
| [docs/](./) | Plan, design spec, wireframes, milestone reports |
| [cmake/Product.cmake](../cmake/Product.cmake) | Product naming in one place |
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

```bash
build\bin\reflekt-cli.exe self-test --quick --out build\out
```

The tester self-test, the same run as Studio's **Self-test** page: see [self-test.md](self-test.md).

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

This stages the build and creates `build\installer\Reflekt-<version>-setup.exe` with Inno Setup 6 (`winget install JRSoftware.InnoSetup`).

Installed copies update themselves from this repository's GitHub releases: they download a signed update in the background and install it when Reflekt closes, or show an Update button if automatic installs are off. To publish a version, raise `REFLEKT_VERSION`, merge it into `main`, and run `scripts\release\release.ps1 -Notes "What changed"`. Signing key, release steps and details are in [docs/updates.md](updates.md). The **Reflekt release** workflow can do the same on GitHub's runners, with optional code signing: see [release-on-github](release-on-github.md).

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

The last one renders every page (44 screens, light and dark) to PNG and exits with the number of Qt/QML warnings. Set `REFLEKT_STORE_DIR` to point any of these at a scratch scene store. Translations live in [studio/i18n](../studio/i18n); after changing UI text run `cmake --build build --target update_translations`.

## Reflekt Transcode
```bash
build\bin\ReflektTranscode.exe
```

This is the batch queue and watch folders, using the same scenes and engine as the exporter.

To transcode a single file from the command line:

```bash
build\bin\reflekt-cli.exe transcode library\youtube-1080p60-nvenc-hevc.json -i in.mov -o out.mp4
```

## Quality checks
To run every test suite:

```bash
ctest --test-dir build --output-on-failure
```

For the leak check, run `reflekt-soak`. It repeats exports and transcodes in one process and fails if memory, handles or threads keep growing.

```bash
build\bin\reflekt-soak.exe 900
```

For the AddressSanitizer build of the core and tests, configure a separate build folder, then build and run it from a VS developer prompt:

```bash
cmake -S . -B build-asan -G Ninja -DREFLEKT_ASAN=ON -DREFLEKT_BUILD_STUDIO=OFF -DREFLEKT_BUILD_PREMIERE=OFF
```

To compare Reflekt with the ffmpeg command line on the same source, with NVENC (needs an NVIDIA GPU):

```bash
tests\bench\engine-bench.ps1
```

Results go to `build\bench\engine.md`. The benchmarks that need no GPU run on GitHub Actions; see [tests/bench/README.md](../tests/bench/README.md).
