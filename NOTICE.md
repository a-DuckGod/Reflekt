# Reflekt — notices

Reflekt (the core, the Premiere Pro / Media Encoder exporter, Reflekt Studio and
Reflekt Transcode) is free software: you can redistribute it and/or modify it
under the terms of the GNU General Public License, version 3 (see `LICENSE`).

## Additional permission (GPL-3 section 7) — draft, to be reviewed before the first public release

As a special exception, the copyright holders of Reflekt give you permission to
link Reflekt's exporter plug-in with the Adobe Premiere Pro C++ SDK headers and
to run it inside Adobe Premiere Pro, Adobe Media Encoder and other Adobe host
applications, and to convey the resulting work, without the SDK or the host
applications being covered by the GPL. This permission covers only Reflekt's own
code; it does not extend to third-party components (such as FFmpeg, x264 or x265)
whose copyright Reflekt's authors do not hold.

## Third-party components shipped with Reflekt

| Component | Licence | Where |
|---|---|---|
| FFmpeg 8.1 (GPL build: includes x264, x265 and other GPL libraries), DLLs renamed `rk*.dll` | GPL version 3 or later | `bin\ffmpeg\`, licence in `licenses\FFmpeg.txt`. Source: https://ffmpeg.org/ and the build's configuration (shown in Reflekt Studio → Settings) |
| Qt 6.8 (Core, Gui, Qml, Quick, Quick Controls 2 and their dependencies), dynamically linked | LGPL version 3 | `bin\Qt6*.dll`, `bin\qml\`, `bin\platforms\`; source: https://download.qt.io/ |
| nlohmann/json | MIT | compiled in |
| doctest (tests only, not shipped) | MIT | — |

The Adobe Premiere Pro C++ SDK is used under Adobe's SDK licence; it is not
redistributed with Reflekt.
