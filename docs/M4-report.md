# M4 — Network outputs, post-processing, Reflekt Transcode, installer, updates: report (2026-10-18)

M2 and M3 leftovers were fixed first; they are listed at the end.

## What was built
| Piece | Where |
|---|---|
| **Network outputs.** Each target has its own writer thread and packet queue, so a slow server never stalls the encoders or file outputs. Connects and writes can be interrupted by cancel or failure. Default I/O timeout is 10 s unless the scene sets `rw_timeout`/`timeout`. A non-fatal target ~10 s behind is dropped with a warning. Container hints for RTMP→FLV and SRT/UDP→MPEG-TS. | [core/src/export.cpp](../core/src/export.cpp), [validate.cpp](../core/src/validate.cpp) |
| **Post-processing.** Runs a command after a successful export, with result tokens (`{output_path} {output_dir} {output_name} {duration} {frames} {size_bytes}` plus the filename tokens), a hidden window, output to the log and a timeout. Commands run only once **approved on this PC**: Studio approves what you type and asks before approving one that arrived in a scene. | [core/src/postprocess.cpp](../core/src/postprocess.cpp), Studio inspector |
| **Transcode engine.** `rk_media_probe_json` and `rk_transcode_*` decode a file and push it through the plug-in's export path. Frames keep their own pixel format, so 10-bit 4:2:2 stays 10-bit 4:2:2. File chapters are kept. A few damaged packets are skipped, as ffmpeg does; read errors fail the job. | [core/src/transcode.cpp](../core/src/transcode.cpp) |
| **Reflekt Transcode app:**<ul><li>Queue: drag and drop of files and folders, scene per file, output next to the source or into a folder with a name pattern (never overwrites the source or an existing file), 1–4 at a time, progress/fps/ETA, retry/cancel/reveal.</li><li>Watch folders: a file is queued once it has stopped growing and nothing is writing it; each file once (remembered across restarts); outputs ignored; optional move to `Done`.</li><li>Single instance; EN/TR.</li></ul> | [transcode/](../transcode) |
| **Shared UI module** `Reflekt.Ui`: theme, controls, keyboard focus ring, combo that keeps its value, update UI | [ui/](../ui) |
| **Installer** (Inno Setup, chosen in M4). Components: core, exporter, Studio, Transcode, FFmpeg. **Adobe hosts page** lists the MediaCore folders from the registry, each with a found/not-found check, plus a custom folder. Asks you to close Premiere/AME. Silent mode for updates keeps previous choices. Uninstall removes the exporter from every folder it was copied to and keeps user data. EN/TR. | [installer/reflekt.iss](../installer/reflekt.iss), [scripts/build-installer.ps1](../scripts/build-installer.ps1) |
| **Signed updates.**<ul><li>Studio and Transcode check `latest.json` daily; it must carry an ECDSA P-256 signature from the key built into Reflekt.</li><li>The download must match the signed SHA-256. HTTPS only (plain HTTP only for localhost).</li><li>Install runs setup silently and the app reopens; refused while Premiere/AME run.</li><li>Key and publish scripts, plus hosting notes for your Umbrel (Cloudflare Tunnel).</li></ul> | [studio/src/Updater.cpp](../studio/src/Updater.cpp), [UpdateCheck.cpp](../studio/src/UpdateCheck.cpp), [scripts/release/](../scripts/release), [docs/updates.md](updates.md) |
| GPL-3 `LICENSE` (FSF text, hash verified) and `NOTICE.md` (third-party licences; draft Adobe-SDK linking exception, to be reviewed) | repo root |

## What was compiled and run (measured)
- **Build:** core, plug-in, CLI, Studio, Transcode and tests all build with 0 warnings.
- **CTest 4/4:**
  - `reflekt-tests` 54/54. New tests:
    - network: a local TCP receiver gets all 30 frames plus audio alongside the file; unreachable output is skipped (non-fatal) or fails the export and removes the partial file (fatal); a server that stops reading is bounded by the I/O timeout (export done in 2.4 s with the file complete)
    - post-process: not run until approved; once approved it runs with the right tokens
    - transcode: FFV1 10-bit 4:2:2 + 5.1 PCM → FFV1 + FLAC is **bit-exact** and keeps 10-bit 4:2:2, 5.1 and chapters; H.264 source; damaged packets skipped; cancel removes the partial file; non-media file gives a readable error
  - `studio-tests` 21/21, including updates: version/URL rules; signature accepted, tampered rejected, other key rejected, unsigned rejected; **full flow against a local web server**: manifest → available → download → checksum verified → installer handed over; a manifest from another key is ignored; a swapped installer is deleted and never started; refused while Premiere runs.
  - `transcode-tests` 11/11: naming, stability, real watch folder (a file still open for writing isn't taken; reported once).
  - `reflekt-clash-test`.
- **Signing interop:** `scripts/release/test-signing.ps1`. A manifest signed by the real PowerShell/.NET script, with non-ASCII notes, verifies in Reflekt; a tampered one doesn't.
- **Plug-in harness:** all scenarios pass.
- **Self-tests:** Studio, 16 screens with 0 warnings, including Turkish, the post-process and network forms and keyboard focus. Transcode, 8 screens with 0 warnings: 3 real transcodes (ProRes 10-bit MOV, H.264 MP4, WAV) through the "Twitch archive · NVENC H.264" scene, outputs checked with ffprobe, the source never overwritten.
- **Installer, on this PC.** `Reflekt-0.2.0-setup.exe` is 72.7 MB. In a separate test folder, without the exporter component (Premiere was open):
  - silent install: files, FFmpeg, Start menu shortcuts and the "Reflekt 0.2.0" Apps entry all present;
  - installed Studio and Transcode self-tests pass, core 0.2.0 loading FFmpeg from the installed folder;
  - updater-style silent re-install keeps the folder and options and relaunches Studio;
  - silent uninstall removes everything and keeps the 18 user scenes; the dev install and the Premiere plug-in are untouched.
- **Mica:** real screen captures of the window in light and dark (not the self-test's own render).

## Not verified yet
- **Installer with the exporter component, done 2026-10-18 with Premiere closed:**
  - The Adobe hosts page was captured from an unelevated preview build. It found the MediaCore folder (now also naming Premiere Pro 26.0, Premiere Pro (Beta) 27.0 and Media Encoder 2026).
  - The real installer (`/SILENT`, all components, over the dev install) closed the running Studio through Restart Manager and copied the exporter into `MediaCore\Reflekt`. `plugin-targets.txt` is recorded and the Apps entry reads "Reflekt 0.2.0". The installed `Reflekt.prm` and `reflekt_core.dll` are byte-identical to the tested build.
  - Premiere Pro 26 then reported "This plugin was recognized by loader" for the installed `Reflekt.prm`.
  - Still open: an export from Premiere using the installed build. The core only loads when an export dialog opens, so this needs a project.
- **A real update over the internet:** your Umbrel + Cloudflare Tunnel isn't set up yet. The flow was tested end to end against a local server; the HTTPS path through WinHTTP to a real host is untested.
- **Network outputs to real services:** RTMP to Twitch/YouTube, SRT to a real receiver. Tested only against local TCP.
- **Code signing of setup.exe:** none, so SmartScreen warns on first download. Needs a certificate.

## M2/M3 problems fixed in this milestone
- `h264_mf`/`hevc_mf` could unbalance the host thread's COM apartment: encoders now live entirely on worker threads (test included).
- **Light theme** had black content and a dark title bar. Mica is now on the title bar only, because client-area Mica doesn't composite with Qt Quick's Direct3D swap chain; the content uses solid theme colours. The theme switch now re-applies the title bar.
- **Keyboard:**
  - a visible focus ring on every control during keyboard navigation;
  - scene tabs are focusable;
  - Tab no longer traps in the Description box;
  - Ctrl+Y works.
- "Open in Reflekt Studio" brings Studio to the front.
- Outside edits that keep the revision number are detected: banner, and no silent overwrite.
- The `scale` filter is back in the palette, with better search ranking.
- Combo boxes keep their value across a language switch (Log detail reset to Errors).
- Readable highlighted list and menu items in both themes; untranslated placeholders and Turkish phrasing fixed; node titles and platform names re-translate live.
- HW-probe noise moved to DEBUG.
- ProRes size text corrected.
