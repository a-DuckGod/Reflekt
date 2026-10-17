# M2 — Testing Reflekt inside Premiere Pro and Media Encoder

About 10 minutes. Write down what you see at each **Check** and tell me any that differ.
Logs for every step are written to `%LOCALAPPDATA%\Reflekt\logs\Adobe_Premiere_Pro-*.log` (or `Adobe_Media_Encoder-*.log`).

## 0. Install (already done on this PC)
- Plug-in: `C:\Program Files\Adobe\Common\Plug-ins\7.0\MediaCore\Reflekt\Reflekt.prm`
- Core and FFmpeg: `C:\Program Files\Reflekt\bin\`
- Reinstall after a rebuild: close Premiere and AME, then run `scripts\install-dev.ps1` and approve the UAC prompt. To remove: `scripts\install-dev.ps1 -Uninstall`.

## 1. Test sequence
1. In Premiere, create a new project and a new sequence (for example AVCHD 1080p30 or 1080p60).
2. Put about 10 seconds of any clip on it. If you have none, use **File → New → Bars and Tone** plus a **Title** on V2.
3. Add **two sequence markers** (press M at 0 s and around 5 s) and name them "Intro" and "Second".

## 2. Export page shows Reflekt
1. Open **File → Export → Media** (or the Export tab).
2. **Check:** **Reflekt** is in the **Format** list. Select it.
3. **Check:** the settings show the normal Video and Audio sections (frame size, frame rate, field order, aspect, sample rate, channels), plus a **Reflekt** section containing:
   - Scene
   - Summary
   - Open in Reflekt Studio…
   - Refresh
4. **Check:** the Scene list contains **YouTube 1080p60 · NVENC HEVC (SDR)**. It is copied into your scene library on first use.
5. **Check:** the Summary reads roughly `hevc_nvenc CQ 19 10-bit · aac 320k · mp4 — ✓ ready`.
6. **Check:** the output file name ends in **.mp4**.

## 3. Export
1. Click **Export**.
2. **Check:** the progress bar moves, and the export finishes without an error.
3. Open the file in a player (or send me the path and I'll run ffprobe). Check that:
   - the picture is **the right way up**
   - colours look normal
   - audio plays
   - there are **2 chapters** named Intro and Second (MPC-HC / VLC → Playback → Chapter)
4. Note the export time shown by Premiere, or the "export finished … fps" line in the Reflekt log.

## 4. Cancel
1. Export again and press **Cancel** halfway.
2. **Check:** Premiere reports the export was cancelled, and **no partial file** is left in the output folder.

## 5. 5.1 audio
1. In the Audio section, set Channels to **5.1** and export.
2. **Check:** the file has 6-channel audio, with the centre and LFE in the right speakers.

## 6. Media Encoder
1. In Premiere's Export page, choose **Send to Media Encoder** (or File → Export → Media → Queue).
2. In AME, **Check:** the queue item shows **Reflekt** with the same summary. Start the queue.
3. **Check:** the encode completes and the file plays.
4. Save a preset in AME (Format **Reflekt**, any name), apply it to a new queue item, and encode again. This checks that the scene snapshot is saved inside presets.

## 7. Live scene changes
1. With the export settings open, edit `%LOCALAPPDATA%\Reflekt\scenes\6f1c2b0e-3a4d-4c1e-9b7a-2d5e8f9a0b11.json` in Notepad: change `"cq": "19"` to `"cq": "23"` and save.
2. Click **Refresh**.
3. **Check:** the Summary now shows **CQ 23**.

## 8. HDR (only if you have an HDR sequence)
1. Use a sequence set to Rec. 2100 PQ, and a scene whose video input has `"colorTransfer": "smpte2084"`. Use the HDR10 test scene in `tests/prm_host/scenes/hdr.json` as a base, but with `hevc_nvenc` and `p010le` instead of libx265.
2. **Check:** the file is tagged BT.2020 / PQ, and highlights aren't clipped or washed out.

## If something goes wrong
Send me:
- the newest file in `%LOCALAPPDATA%\Reflekt\logs\`
- `%APPDATA%\Adobe\Premiere Pro\26.0\Plugin Loading.log`

If the picture is upside down, set the environment variable `REFLEKT_PR_TOPDOWN=1`, restart Premiere, and tell me. That tells me which way Premiere stores rows, so I can fix it in code.
