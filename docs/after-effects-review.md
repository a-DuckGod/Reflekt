# After Effects output module: review against Adobe's SDK

December 2026. A line-by-line review of `plugin/ae/src` (aeio_main.cpp, ae_bridge, ae_host,
ae_dialog, the PiPL) against Adobe's After Effects SDK Guide
(<https://ae-plugins.docsforadobe.dev/>: "AEIOs", "New Kids On The Function Block",
"Calling Sequence", "AEIO_ModuleInfo", "Implementation Details", "AEGP Suites",
"What's New"). The SDK itself needs an Adobe sign-in, so the review was done against the
Guide, with the SDK layer compiled here against stand-in headers written from the Guide.
Anything that depends on the real headers or on AE's behaviour at render time is marked
**needs AE** and is on the checklist at the end.

Severity: **High** can stop the plug-in building or loading, or lose a render.
**Medium** is wrong behaviour a user will meet. **Low** is a rough edge.
**Info** is a limit to know about.

## Findings

### 1. A function-block member that the documented SDK doesn't have (High, fixed)
`EntryPointFunc` set `f.AEIO_AddMarker2 = nullptr`. The Guide's `AEIO_FunctionBlock4`
lists `AEIO_AddMarker` and `AEIO_AddMarker3` but no `AEIO_AddMarker2`; naming a member a
header lacks stops the build. The three `= nullptr` lines were also redundant, since the
block is zeroed with `memset` first. **Fix:** removed them; the unused members stay null.

### 2. `AEIO_AddSoundChunk`'s parameters (High, needs AE)
The code takes `(basic, outH, const A_Time* start, A_u_long num_samples, const void* data)`,
as the SDK's IO sample does. The Guide's table shows an older form with an
`AEIO_SndWorldH`. Whichever the installed SDK has, the compiler says so: a mismatch is a
build error naming this member, not a silent fault. If the header has the sound-world form,
the audio path must read samples through the Sound Data suite instead.

### 3. Error messages with non-English text (Medium, fixed)
`report()` used `AEGP_ReportInfo`, which takes `A_char`. Reflekt's messages carry UTF-8
file paths and scene names, so "Masaüstü" would show as mojibake. **Fix:** uses
`AEGP_ReportInfoUnicode` (UtilitySuite6, AE CC 12.0 and later: "Displays dialog with name
of plug-in followed by the Unicode message"). `AEIO_Verbiage` (the name and description in
the render queue) is `A_char` with no Unicode form: **needs AE** to see how non-ASCII scene
names show there.

### 4. The same error shown two or three times (Medium, fixed)
When a frame failed, `AddFrame` showed the error, AE showed its own, and then `EndAdding`'s
`finish()` failed and showed it again. **Fix:** each render shows Reflekt's error once.

### 5. Unfinished renders at quit (Medium, fixed)
Renders are kept in a map until `EndAdding`. If AE quit without sending it (a crash
mid-render, a forced quit), the map's destructor ran at DLL unload and called into
`reflekt_core.dll`, which may already be unloaded: a crash on exit. **Fix:** the map is
never destroyed, and `AEGP_RegisterDeathHook` ("Called when the application quits") ends
any leftover render while the core is loaded, which also removes its partial file.

### 6. A new output module doesn't take the scene's depth (Low, fixed)
Only Format Options' OK set the module's depth to what the scene needs, so a module that
picked up the first scene by default rendered at AE's default (Millions of Colors). **Fix:**
`InitOutputSpec` sets the depth for a new module. A saved module keeps the user's choice.

### 7. Depth that doesn't fit the scene isn't explained (Low, fixed)
If the user later sets Depth to Millions of Colors for an alpha or 10-bit scene, the render
silently loses alpha or bits. Changing the conversion to guess around this would risk
wrong edges, so it is left as AE delivers it. **Fix:** the render queue's description of the
module says what the scene needs (`depth_advice`, tested).

### 8. The reserved output file (Medium, needs AE)
`AEGP_GetOutSpecFilePath` returns `file_reservedPB`; the Guide says "If file_rsrvdPB
returns TRUE, the plug-in should not overwrite it", because AE has created the empty file
itself (used by network and watch-folder renders). Reflekt writes the scene's extension, so
when that differs from `.mp4` it deletes AE's empty `.mp4` and writes a new name. That is
right for a single machine; with watch-folder renders another machine may see the missing
placeholder. **Recommendation:** test a watch-folder render before claiming support.

### 9. The file name AE knows isn't the file written (Medium, recommendation)
AE checks for an existing file, and Post-Render Action > Import looks for, the `.mp4` name
in Output To. A `.mov` or `.mkv` scene writes another name, so AE won't warn before
replacing an existing `.mov`, and Import finds nothing. **Recommendation:** implement
`AEIO_GetOutputSuffix` to give AE the scene's extension (the buffer size for the suffix is
not documented: **needs AE** with a 4-letter extension such as `.webm`).

### 10. Extensions list in `AEIO_ModuleInfo` (Info)
The Guide: the first `num_filetypes + num_extensions + num_clips` entries of `read_kinds`
must be filled in order. Reflekt sets one file type and one extension but fills only the
first. The module is output only (`VerifyFileImportable` says no), so AE has no reason to
read the second; left as is, listed for completeness.

### 11. Field rendering and pulldown (Medium, recommendation)
The file is always tagged progressive. If Render Settings > Field Render is on, AE sends
interlaced frames and the file is mislabelled. **Recommendation:** read
`AEGP_GetOutSpecInterlaceLabel` / `AEGP_GetOutSpecPullDown` in `StartAdding` and pass the
field order to the core, or refuse field-rendered output with a clear message.

### 12. HDR colour (Medium, recommendation)
A PQ or HLG scene is tagged Rec.2020 but the pixels are whatever the output module's
Output Profile makes them. **Recommendation:** check the profile with
`AEGP_GetNewOutSpecColorProfile` and warn when it isn't Rec.2100. OCIO/ACES colour
management in AE 24+ is untested (**needs AE**).

### 13. Threads, Multi-Frame Rendering and sound order (needs AE)
The Guide notes "You may get frames passed in the project bit-depth instead of the final
output": `AddFrame` reads the real format with `PF_GetPixelFormat`, which is right. The
Guide doesn't say which thread calls `AddFrame` with MFR (AE 22+) or whether frames always
arrive in order; Reflekt's `Export` locks and reorders, so either works, but memory use if
AE sends all sound first is unmeasured. `UserAudioOptionsDialog` and `ReportInfoUnicode`
from a render thread are also unchecked.

### 14. Platforms (Info)
The PiPL has an ARM64 entry, but the core DLL is x64 only and the SSE4.1 pixel converter (PR 22) doesn't
build for ARM64, so Windows on Arm AE (25.6+) can't use Reflekt yet. macOS isn't supported
(the host layer is Win32).

## Checked and right
Entry point and `extern "C"` export; PiPL shape (matches the SDK's IO sample);
`AEGP_RegisterIO` with a stack function block (AE copies it); depth flags
(`CAN_DRAW_DEEP`, `CAN_DRAW_FLOAT`, `CAN_DO_AUDIO_32`); AE's ARGB order; 16 bpc on AE's
0..32768 scale; float superwhite kept; straight vs premultiplied alpha read from the
frame's label; 16.16 frame rates to exact rationals (23.976, 29.97, 59.94); sound formats
and rates; silence when Audio Output is off; frame size from the module and a size mismatch
refused; ignoring `origin0`; options flattened with a version and freed once; the Format
Options dialog template; `Idle` returns no error rather than `USE_DFLT_CALLBACK`, which the
Guide doesn't allow there. `GetSizes` and `GetOutputSuffix` also return
`USE_DFLT_CALLBACK`; the Guide lists it for `InitOutputSpec`, `DisposeOutputOptions`,
`SetOutputFile` and `WriteLabels` but is silent on these two (**needs AE**: checklist 12).

## Checklist: only a real After Effects can tell
1. The SDK layer builds (findings 1 and 2; a build error names the member).
2. A Turkish or other non-ASCII scene name and output path: error text reads correctly
   (finding 3), and the render queue description (finding 3).
3. Force an error mid-render (full disk, or delete the output folder): one Reflekt message.
4. Quit AE during a render: no crash, no partial file left.
5. Add a new output module, pick Reflekt: Depth already matches the first scene.
6. Set Depth to Millions of Colors with an alpha scene: the description says so.
7. A `.mov` scene: the file appears; note what Post-Render Import does (finding 9).
8. Field Render on in Render Settings: what the file is tagged as (finding 11).
9. An HDR scene with and without a Rec.2100 Output Profile (finding 12).
10. Multi-Frame Rendering on, a long comp with sound: in sync, memory steady (finding 13).
11. Save, close, reopen; save as a template; `aerender` with the template.
12. A render to a nearly full disk: AE's own disk-space warning, or Reflekt's error.
