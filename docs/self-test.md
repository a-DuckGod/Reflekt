# Self-test

The self-test checks that Reflekt works on a tester's PC without Premiere Pro. It exports short
test clips through the same engine the exporter uses, checks every file it wrote, and saves the
results, the PC's hardware and software versions and Reflekt's logs as one zip to send back.

## Running it

- **Reflekt Studio:** click **Self-test** in the sidebar, then **Run self-test**. The page shows
  each check as it finishes. **Stop and save** ends the run after the check under way and still
  saves what ran. The zip of a stopped run says so at the top of `summary.txt` ("stopped before
  the end", and how many checks didn't run), lists those checks under "Didn't run", and has
  `"stoppedEarly": true` and `notRun` in `report.json`. Ctrl+C on the command line does the same. When it's done, **Show in folder** opens File Explorer at the zip.
- **Command line:** `reflekt-cli self-test` in `C:\Program Files\Reflekt\bin` (or a build's
  `build\bin`).

  | Option | |
  |---|---|
  | `--quick` | fewer checks and smaller frames: about a minute |
  | `--out DIR` | where the zip goes (default: the Desktop) |
  | `--keep` | keep the test clips; the report says where they are |
  | `--progress-json` | one JSON object per line on stdout (what Studio reads) |

  The exit code is 0 when nothing failed, 1 when a check failed, 2 for a wrong argument and 3
  when Reflekt couldn't start or the zip couldn't be saved.

The zip is named `Reflekt self-test <version> <date> <time>.zip`. The test clips go to
`%TEMP%\Reflekt self-test` and are deleted as each check ends.

A full run took 39 seconds on a 4-thread cloud machine with no graphics card. A PC that has
graphics card encoders runs about a dozen more checks.

## What it checks

Every check exports with synthetic video (a moving test pattern) and audio (a tone per channel)
and then checks the file it wrote:

- **Readable:** the container, the video codec, width, height, frame rate and pixel format, the
  audio codec, channels and streams, the language tags and the chapters, read with Reflekt's
  own probe (`ffprobe` isn't installed with Reflekt).
- **Plays to the end:** the whole file is decoded through Reflekt Transcode's engine, and the
  number of decoded video frames must equal the number exported.
- **Length:** within 0.2 seconds and 2 frames of what was exported.
- **Size, where a check sets a limit:** under the limit, and not far under it.
- **Loudness, where a check normalizes it:** measured to EBU R128 (ITU-R BS.1770-4) in the
  self-test itself, within 1.5 LU of the target.

| Group | Checks |
|---|---|
| Graphics card encoders | H.264, HEVC and AV1 on NVIDIA (NVENC), AMD (AMF) and Intel (Quick Sync): 1080p59.94 with AAC in MP4, 10-bit for HEVC and AV1 where the encoder takes it. The stand-in that presets use when a card can't run is turned off here, so a broken encoder fails instead of quietly running on another one. An encoder this PC doesn't have is **skipped** with the reason, not failed. |
| Processor encoders | x264, x265 10-bit, SVT-AV1 10-bit |
| Master codecs | ProRes 422 HQ and DNxHR HQX with 24-bit PCM in MOV, FFV1 with FLAC in MKV |
| Built-in presets | every preset in the library folder, exactly as Premiere would run it, at its own size (Shorts at 1080x1920, the 4K presets at 3840x2160). A preset whose graphics card encoder can't run here uses its stand-in, and the result names it. The quick run scales the presets to 360p. |
| Features | fit a file in 1 MB (x264, and the graphics card's H.264 when there is one), loudness normalization to -14 LUFS as Quick mode's YouTube setting does, three audio tracks to three streams with language tags, markers to chapters in MP4 and MKV, 5.1 surround, vertical 1080x1920, 23.976 and 29.97 fps, a Reflekt Transcode batch of two files to 720p, and 4K60 HEVC 10-bit on the graphics card (full run only) |
| Sizes and file names | an odd size (1281x721: it passes if the file is made or if Reflekt refuses with a message that names the size), 1366x768 on the processor and the graphics card, 426x240, a folder and file name with Turkish and Japanese letters, and a file name with spaces, an apostrophe, brackets, `&`, `%` and `#` |

**Not part of the self-test:** exporting from Premiere Pro, Media Encoder and After Effects
themselves. Those steps stay in the tester checklist.

## What's in the zip

| File | |
|---|---|
| `summary.txt` | the results to read: counts, this PC, the failures first, then every check |
| `report.json` | the same with each check's measurements, for tools |
| `system.json` | Windows version and build, processor, memory, graphics cards with memory and driver version, the FFmpeg version and license, Premiere Pro, Media Encoder and After Effects versions found in Program Files (Beta installs included; a folder an uninstall left empty is left out), and whether the Reflekt exporter is installed |
| `logs/` | Reflekt's logs from `%LOCALAPPDATA%\Reflekt\logs`, newest first, up to 20 MB |

Nothing is sent anywhere; the tester chooses whether to share the zip. The user's profile
folder is replaced with `%USERPROFILE%` everywhere in the zip, logs included, so the Windows user
name doesn't appear in paths. The logs can still name files the tester exported before, and the
folders they were in when those aren't under the profile folder.

## For developers

| | |
|---|---|
| [cli/selftest.cpp](../cli/selftest.cpp) | the checks, the file checks, system info, the report and the zip; portable, so the tests run it on Windows and Linux |
| [cli/loudness.cpp](../cli/loudness.cpp) | the EBU R128 meter |
| [cli/zipwriter.cpp](../cli/zipwriter.cpp) | a small ZIP writer (stored entries, UTF-8 names) |
| [cli/main.cpp](../cli/main.cpp) | `reflekt-cli self-test` |
| [studio/src/SelfCheck.cpp](../studio/src/SelfCheck.cpp), [studio/qml/SelfTestPage.qml](../studio/qml/SelfTestPage.qml) | Studio's page, which runs `reflekt-cli.exe self-test --progress-json` beside `ReflektStudio.exe` and writes `stop` to it for **Stop and save** |
| [tests/test_selftest.cpp](../tests/test_selftest.cpp) | the zip, the meter, the redaction, the plan, and the checks themselves |

To add a check, add it to `selftest::plan()` with what it should produce in `expect`. To see a
whole run with its summary: `reflekt-tests -tc="self-test: full run*" --no-skip`.

Studio's own `--self-test <dir>` flag is a different thing: it renders every page to PNG files
for review and counts QML warnings.
