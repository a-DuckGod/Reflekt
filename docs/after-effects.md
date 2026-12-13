# Reflekt in After Effects

Reflekt shows up in After Effects as an output-module **Format**, next to QuickTime and
AVI. Pick it in **Output Module Settings**, choose a scene under **Format Options…**, and
the render queue encodes with that scene: the same scenes, store and encoders as Premiere
Pro and Media Encoder.

## How it works

After Effects loads output modules ("AEIO") from AEGP plug-ins. `Reflekt.aex` is one:

| Part | What it does | Needs Adobe's SDK |
|---|---|---|
| `plugin/ae/src/aeio_main.cpp`, `ReflektAE_PiPL.r` | Registers the module and turns AE's callbacks into the calls below | Yes |
| `plugin/ae/src/ae_bridge.*` | Options AE saves, frame rate and time maths, ARGB to BGRA (8/16/32-bit, premultiplied or straight), sound to float, the export itself (repeated frames, gaps, sound paced to the video) | No, tested on GitHub (`tests/test_ae_bridge.cpp`) |
| `plugin/ae/src/ae_host.*` | Loads `reflekt_core.dll` from the Reflekt folder, lists scenes, opens Reflekt Studio | No, compiled on GitHub |
| `plugin/ae/src/ae_dialog.*` | The Format Options window | No, compiled on GitHub |

What it does with a render:

- **Scene:** the render item keeps a copy of the scene picked in Format Options, so a queued
  render encodes what you saw even if the scene changes later. Opening Format Options again
  and pressing OK takes the scene as it is in Reflekt now.
- **File name:** AE's Output To name ends in `.mp4`; Reflekt writes the scene's own
  extension (`.mkv`, `.mov`, `.webm`…) next to it.
- **Depth:** pressing OK in Format Options sets the output module's depth to what the scene
  needs: Millions of Colors for 8-bit scenes, Trillions for 10-bit and up, and "+" (alpha)
  when the scene keeps alpha. AE renders at that depth; frames at other depths are converted.
- **Alpha:** a scene that keeps alpha gets straight alpha. Any other scene gets the picture
  composited on black, as Premiere does.
- **HDR:** a PQ or HLG scene is tagged Rec.2020 with its curve. Set the output module's
  **Color > Output Profile** to the matching Rec.2100 profile so the pixels match the tags.
- **Sound:** turn on **Audio Output** in the output module to include the comp's sound.
  If it is off and the scene writes audio, the file gets silence of the right length.
  AE sends one stereo or mono mix, so a scene that asks for separate Premiere tracks gets
  only its "mix" inputs.
- **Stopping a render** keeps the frames written so far, like AE's own formats.

Not done yet: comp markers as chapters, interlaced output (the file is tagged progressive,
so leave Render Settings > Field Render off), and Reflekt in the installer (it needs the
SDK to build, see below). [after-effects-review.md](after-effects-review.md) lists what
was checked against Adobe's SDK and what still needs a real After Effects to confirm.

## Building Reflekt.aex (on a PC with the SDK)

GitHub's runners build and test everything except the SDK layer: the After Effects SDK
needs an Adobe sign-in to download and can't be shared, like the Premiere SDK.

1. Download the **After Effects SDK** (Windows) from Adobe's developer site and unzip it to
   `third_party/ae-sdk`, so that `third_party/ae-sdk/Examples/Headers/AE_IO.h` exists
   (git ignores this folder). Or pass `-DREFLEKT_AE_SDK=<folder>`.
2. Configure and build as usual, from a Visual Studio x64 developer prompt:
   ```
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
   cmake --build build --target reflekt_ae
   ```
   The result is `build\bin\Reflekt.aex`.
3. Copy `Reflekt.aex` into After Effects' plug-ins folder, for example
   `C:\Program Files\Adobe\Adobe After Effects 2026\Support Files\Plug-ins\Reflekt\`.
   Reflekt itself (0.3.3 or later) must be installed: the module loads the core from the
   Reflekt folder (or from `%REFLEKT_CORE_DIR%`).

If the build stops in `aeio_main.cpp`, it is most likely a callback whose parameter types
differ in your SDK version: the compiler names the function-block member and both types.

## Checking it in After Effects

1. Start After Effects. **Composition > Add to Render Queue** on a short comp with sound.
2. Click the output module. **Format** lists **Reflekt**. Pick it.
3. **Format Options…** opens the Reflekt window: the scene list matches Reflekt Studio's,
   the text under it says what the scene writes, **Open in Reflekt Studio…** opens it.
   Pick an H.264 + AAC scene, press OK. Turn on **Audio Output**. Press OK.
4. Render. The file appears next to the Output To name, with the scene's extension. It
   plays, its length and frame rate match the comp (try 23.976 and 29.97 comps), and the
   sound is in sync at the end.
5. Repeat with a scene that keeps alpha (for example ProRes 4444): the output module shows
   RGB + Alpha after Format Options; the file has alpha where the comp is transparent.
6. Repeat with a 16 bpc project and a 10-bit scene: no banding in a gradient.
7. Stop a render halfway: the partial file plays.
8. Save the project, close and reopen it: the render item still shows Reflekt and the scene.
   Save the output module as a template and use it on another comp.
9. Render from the command line: `aerender -project <file.aep> -comp <name> -OMtemplate <template>`.
10. Reflekt's log (Reflekt Studio, Settings > Open log folder) has a line for each render.

## Licence

Reflekt is GPL-3 with an additional permission in `NOTICE.md` for linking with Adobe's SDK
headers. That permission names both the **Premiere Pro C++ SDK** and the **After Effects SDK**,
so a `Reflekt.aex` built from this source can be shared under the same terms as the Premiere
plug-in. The After Effects SDK itself is not redistributed and stays out of the repository.
