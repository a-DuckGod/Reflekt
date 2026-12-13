# Reflekt — notices

Reflekt (the core, the Premiere Pro / Media Encoder exporter, Reflekt Studio and
Reflekt Transcode) is free software: you can redistribute it and/or modify it
under the terms of the GNU General Public License, version 3 (see `LICENSE`).

## Additional permission (GPL-3 section 7) — draft, to be reviewed

As a special exception, the copyright holders of Reflekt give you permission to
link Reflekt's host plug-ins with the Adobe Premiere Pro C++ SDK and the Adobe
After Effects SDK, and to run them inside Adobe Premiere Pro, Adobe Media
Encoder, Adobe After Effects and other Adobe host applications, and to convey
the resulting work, without the SDKs or the host applications being covered by
the GPL. The Corresponding Source of such a work does not need to include the
Adobe SDKs. This permission covers only Reflekt's own code; it does not extend
to third-party components (such as FFmpeg, x264 or x265) whose copyright
Reflekt's authors do not hold.

## Third-party components shipped with Reflekt

| Component | Licence | Where |
|---|---|---|
| FFmpeg 8.1, GPL build (BtbN), with x264, x265, SVT-AV1 and the other libraries listed in its configuration. Its DLLs are renamed `rk*.dll` and their import names patched by [`scripts/rename-ffmpeg.ps1`](scripts/rename-ffmpeg.ps1), which is part of Reflekt's source | GPL version 3 or later | `bin\ffmpeg\`, licence in `licenses\FFmpeg.txt`. The exact configuration is shown in Reflekt Studio → Settings. Source: see below |
| Qt 6.8 (Core, Gui, Qml, Quick, Quick Controls 2 and their dependencies), dynamically linked and unmodified | LGPL version 3 | `bin\Qt6*.dll`, `bin\qml\`, `bin\platforms\`, `bin\imageformats\`; licence in `licenses\LGPL-3.0.txt` (with the GPL in `licenses\Reflekt-GPL-3.0.txt`). Source: see below |
| DirectX Shader Compiler (`dxcompiler.dll`, `dxil.dll`), deployed by Qt's `windeployqt` | Microsoft's redistribution terms | `bin\` |
| nlohmann/json | MIT | compiled in; licence in `licenses\nlohmann-json-MIT.txt` |
| doctest (tests only, not shipped) | MIT | — |

The Adobe Premiere Pro C++ SDK and the Adobe After Effects SDK are used under
Adobe's SDK licences. Neither is redistributed with Reflekt or kept in this
repository; developers download them from Adobe.

## Source code

- **Reflekt:** this repository, at the release's tag (`v<version>`).
- **FFmpeg and its libraries:** FFmpeg 8.1 from https://ffmpeg.org/, built with
  the scripts at https://github.com/BtbN/FFmpeg-Builds, which pin the version of
  every library they include.
- **Qt:** https://download.qt.io/archive/qt/6.8/
