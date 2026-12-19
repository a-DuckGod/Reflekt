<p align="center">
  <img src="studio/assets/logo.svg" width="112" alt="Reflekt logo">
</p>

<h1 align="center">Reflekt</h1>

<p align="center">
  <b>Export from Premiere Pro with the full power of FFmpeg. Free and open source.</b>
</p>

<p align="center">
  <a href="https://github.com/a-DuckGod/Reflekt/releases/latest"><b>Download for Windows</b></a>
  ·
  <a href="#how-to-use-it">How to use it</a>
  ·
  <a href="#whats-inside">What's inside</a>
  ·
  <a href="docs/development.md">For developers</a>
</p>

<p align="center">
  <a href="https://github.com/a-DuckGod/Reflekt/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/a-DuckGod/Reflekt?label=download&color=5B67FF"></a>
  <a href="https://github.com/a-DuckGod/Reflekt/actions/workflows/ci.yml"><img alt="Reflekt CI" src="https://github.com/a-DuckGod/Reflekt/actions/workflows/ci.yml/badge.svg"></a>
  <a href="LICENSE"><img alt="Licence: GPL-3" src="https://img.shields.io/badge/licence-GPL--3-C25BE8"></a>
</p>

---

Reflekt adds a new **Format** to Adobe Premiere Pro and Media Encoder. Pick it, pick a preset, and export: Reflekt encodes with FFmpeg, so you get x264, x265, SVT-AV1, your graphics card's encoder, ProRes, DNxHR, lossless FFV1 and more, straight from your timeline.

Presets are made in **Reflekt Studio**, a modern editor where you can describe what you want in plain words ("YouTube 4K, under 2 GB") or build it step by step. **Reflekt Transcode** uses the same presets for batches of files and watch folders.

It's a free, open-source alternative to paid FFmpeg exporters such as Voukoder Pro. No trial, no watermark, no account.

## Why Reflekt

- **As good as Premiere's own export, often faster.** In side-by-side tests on the same 1080p60 sequence, every Reflekt export matched Premiere's quality (VMAF 97.7 to 97.9). Software H.264 finished 24 % faster than Premiere's, and 10-bit HEVC on the graphics card 15 % faster at the same quality ([tests](docs/M5-report.md), [follow-up](docs/M5-followup.md#c-10-bit-sdr-against-premiere-at-matched-settings)).
- **Works on any PC.** Graphics-card presets use NVIDIA, AMD or Intel, whichever you have, and fall back to the processor when there's none.
- **Every codec you need.** H.264, HEVC and AV1 for uploads; ProRes, DNxHR and FFV1 for masters; AAC, FLAC, WAV and MP3 for sound.
- **HDR done right.** HDR10 (PQ) and HLG exports with the correct colour tags and exact white levels.
- **Fits the file size you need.** Tell a preset "fit in 10 MB" and the file stays under it, audio included, however long the clip. It's a ceiling, not a target: a clip that looks right in less stays smaller.
- **Even loudness.** One switch brings your sound to YouTube (−14 LUFS), podcast (−16) or broadcast (−23) loudness.
- **Your markers become chapters**, and 5.1 surround comes out in the right channel order.
- **Safe in the render queue.** A Media Encoder job keeps the preset exactly as it was when you queued it, even if you edit the preset afterwards.
- **Updates itself.** New versions install quietly when you close Reflekt. Every update is signed and checked before it runs.

## What's inside

| | |
|---|---|
| **Reflekt exporter** | A Format in Premiere Pro's Export page and in Media Encoder. Shows your presets, a short summary, and a button that opens the preset in Studio. |
| **Reflekt Studio** | Make and edit presets. **Quick mode** asks a few questions or takes a plain-language description, and the assistant suggests settings you can adjust before saving. **Advanced mode** shows the whole chain as a graph, with every FFmpeg option and filter. Scene Test, Compare, history, light and dark themes, English and Turkish. |
| **Reflekt Transcode** | Drop files or watch folders and convert them with the same presets. Decodes on the graphics card where that's faster, and can run several jobs at once. |
| **Preset library** | Ready-made presets for YouTube (1080p to 4K, SDR and HDR, HEVC and AV1), Shorts, Twitch archives, Discord, gameplay archives, ProRes, DNxHR and lossless masters, and audio masters. |

## Install

1. **Download** the latest `Reflekt-<version>-setup.exe` from the [releases page](https://github.com/a-DuckGod/Reflekt/releases/latest).
2. **Close** Premiere Pro and Media Encoder.
3. **Run the installer.** It finds your Adobe apps and puts the exporter where Premiere Pro and Media Encoder both see it.

Windows may say it protected your PC, because the installer isn't code-signed yet. Click **More info**, then **Run anyway**. Reflekt has applied to the SignPath Foundation for free code signing; see the [code signing policy](docs/code-signing-policy.md).

**You need:** Windows 10 (version 2004) or Windows 11, 64-bit, and Premiere Pro or Media Encoder 2026 or newer.

## How to use it

1. In Premiere Pro, open **File → Export → Media** (or the **Export** tab).
2. Choose **Reflekt** in the **Format** list.
3. Pick a preset in the **Scene** list. The **Summary** shows what it will make, for example `hevc_nvenc CQ 19 10-bit · aac 320k · mp4 — ✓ ready`.
4. Click **Export**, or **Send to Media Encoder** to queue it.

To change a preset or make a new one, click **Open in Reflekt Studio…** next to the Scene list. Save it in Studio and it shows up in Premiere's Scene list. If it doesn't yet, click **Refresh**.

Something not working? Reflekt writes a log for every export in `%LOCALAPPDATA%\Reflekt\logs\`. Please [open an issue](https://github.com/a-DuckGod/Reflekt/issues/new?template=bug_report.yml) and attach it.

To check Reflekt on your PC, open Reflekt Studio and click **Self-test**. It exports short test clips with your graphics card, the processor encoders and every built-in preset, checks each file, and saves the results, system info and logs as one zip on your Desktop that you can attach to an issue ([what it checks](docs/self-test.md)).

## Build it yourself

Reflekt builds with Visual Studio 2022, CMake, Qt 6.8 and a shared FFmpeg 8.1 build. Run `build.cmd`, and see [docs/development.md](docs/development.md) for the layout, the tests, benchmarks, the installer and how releases are published. GitHub Actions builds and tests every change.

## Licence

Reflekt is free software under the [GNU GPL version 3](LICENSE). It ships FFmpeg (GPL) and Qt (LGPL); see [NOTICE.md](NOTICE.md) for the third-party licences and where their source is. Reflekt is not made by or affiliated with Adobe. Premiere Pro, Media Encoder and After Effects are trademarks of Adobe. How releases are built and signed, and what Reflekt sends over the network: [code signing policy](docs/code-signing-policy.md).
