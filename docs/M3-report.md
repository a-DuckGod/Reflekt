# M3 — Reflekt Studio: report (2026-10-17)

## What was built
| Piece | Where |
|---|---|
| Studio app: window, sidebar, scene tabs, pages, status bar, shortcuts, single instance (`--scene <id>` hands over to a running window) | [studio/src/main.cpp](../studio/src/main.cpp), [studio/qml/Main.qml](../studio/qml/Main.qml) |
| Controller exposed to QML (`studio`): scene list, open docs, library, revisions, diff, capabilities, settings, store watcher | [studio/src/Studio.cpp](../studio/src/Studio.cpp) |
| Scene document: typed node/link views, edits, connect rules, undo/redo, validation (debounced), save with revision check, external-change handling | [studio/src/SceneDoc.cpp](../studio/src/SceneDoc.cpp) |
| Quick mode: plain-language settings → complete scene graph, with notes on the choices it made for this machine | [studio/src/QuickGen.cpp](../studio/src/QuickGen.cpp), [studio/qml/QuickPage.qml](../studio/qml/QuickPage.qml) |
| Advanced mode: node graph (pan, wheel zoom, 8-px snap, mini-map, typed/coloured pins, drag-to-connect with ok/why-not hints, right-click searchable palette, keyboard) | [studio/qml/GraphPage.qml](../studio/qml/GraphPage.qml), NodeItem, NodePalette, MiniMap |
| Inspector: scene (name, description = Premiere tooltip, checks with "Allow anyway", estimate, JSON) and per node type; the encoder form lists the encoder's real AVOptions as typed controls, plus HDR side data and a "Will send" preview | [studio/qml/Inspector.qml](../studio/qml/Inspector.qml), [OptionField.qml](../studio/qml/OptionField.qml) |
| Scene Test: runs the real engine on the open scene with synthetic frames and host-like inputs; phase-coloured live log, fps, filter graph | [studio/src/SceneTest.cpp](../studio/src/SceneTest.cpp), [SceneTestPage.qml](../studio/qml/SceneTestPage.qml) |
| Preset library (16 built-in scenes, categories, search, tooltips, missing-encoder chip, Use) | [LibraryPage.qml](../studio/qml/LibraryPage.qml), [library/](../library) |
| Versioning and Compare: every save keeps the previous revision; semantic diff matched by node id | [studio/src/JsonDiff.cpp](../studio/src/JsonDiff.cpp), [DiffPage.qml](../studio/qml/DiffPage.qml) |
| Size estimate (range for constant-quality modes, assumption stated) | [studio/src/Estimate.cpp](../studio/src/Estimate.cpp) |
| English + Turkish (391 strings) | [studio/i18n/reflekt_studio_tr.ts](../studio/i18n/reflekt_studio_tr.ts) |
| Mica backdrop (Windows 11 22H2+) with a solid fallback; light/dark/follow Windows | [studio/src/Mica.cpp](../studio/src/Mica.cpp), [Theme.qml](../studio/qml/Theme.qml) |
| Library sync: built-in scenes are offered once each, never overwrite yours, never come back after you delete them | core `rk_store_sync_library` |
| `--self-test <dir>`: renders 13 screens (light, dark, Turkish, node forms, Scene Test, Compare) to PNG; exit code = number of Qt/QML warnings | [studio/src/main.cpp](../studio/src/main.cpp) |
| Installer now ships Studio and its Qt runtime in `C:\Program Files\Reflekt\bin` | [scripts/install-dev.ps1](../scripts/install-dev.ps1) |

## What was compiled and run (measured)
- **Build:** everything (core, plug-in, CLI, Studio, tests) builds with 0 warnings at `/W4`. Qt headers are treated as external, and C4702 is suppressed for Studio only, because MSVC reports it in Qt's inline code.
- **Tests (CTest, 3/3):**
  - `studio-tests` 16/16: Quick output for every platform validates; quality→CQ mapping; CPU fallback with note; HDR PQ → 10-bit with mastering data; estimates (explicit bitrate, ProRes, ordered range); diff ignores bookkeeping/order and reports one changed option; undo/redo; connect rules (media mismatch, direction, loops, single-input replacement); remove + undo; save conflict detected and resolved with "Keep mine".
  - `reflekt-tests` 44/44.
  - `reflekt-clash-test` passes.
- **Plug-in harness:** all scenarios still pass after the core change below.
- **Self-test** (`ReflektStudio --self-test`) against a scratch store: 0 Qt/QML warnings, clean exit. I looked at all 13 screenshots, including:
  - the graph and encoder inspector showing the 54 real `hevc_nvenc` options
  - the muxer inspector
  - the library and Settings pages
  - dark mode and Turkish
  - Scene Test: a real `hevc_nvenc` + AAC run, 60 frames at 80.7 fps, with live log
  - Compare: rev 1 → rev 2 shows `venc › options › cq 19 → 23`
- **Installed copy:** run from `C:\Program Files\Reflekt\bin` with nothing from the build folder:
  - FFmpeg loads from `bin\ffmpeg`
  - the 16 library scenes sync into an empty store
  - self-test: 0 warnings
- **Single instance:** a second `ReflektStudio --scene <id>` exits in 111 ms and the running window switches to that scene. This is the path the plug-in's "Open in Reflekt Studio" button uses.

## Bugs found and fixed during M3
- **Exit crash in Studio caused by the core (and potentially affecting Premiere):** probing FFmpeg's Media Foundation encoders (`h264_mf`, `hevc_mf`) on the caller's thread tore down that thread's COM state on close, and Qt then crashed at exit. Hardware probes now run on a throwaway thread ([core/src/probe.cpp](../core/src/probe.cpp)).
- **Studio itself:**
  - Shutdown order: the QML scene now goes before the controller, and Scene Test joins its worker.
  - `Theme.onAccent` was parsed as a signal handler.
  - The QML module path was wrong.
  - The graph didn't fit or clip on first show.
  - Compare and the sidebar didn't refresh after a save.
  - A binding loop in the delete dialog after a language switch.
  - Buttons flashed on theme switch.
  - Disabled primary buttons looked enabled in dark mode.
  - CTest didn't register `studio-tests`.

## Not verified yet
- **Real mouse and keyboard use:** dragging nodes and links, the right-click palette, editing inspector fields, keyboard-only navigation, screen reader names. The logic underneath is unit-tested; the UI interactions were only rendered, not driven.
- **Mica:** the self-test turns it off for screenshots, so I haven't seen the real backdrop. Following a live Windows light/dark switch is also untested.
- **Studio ↔ Premiere live sync:** save in Studio, then see it in Premiere's Scene list; and the "Open in Reflekt Studio" button from inside Premiere. Test it with Studio launched normally (Start menu or the button): processes started from the Claude desktop app have their `%LOCALAPPDATA%` writes redirected, so a Studio started by me isn't seen by Premiere.
- **Known risk (fixed):** a real export with `h264_mf` or `hevc_mf` used to open and close the encoder on the host's thread ([core/src/export.cpp](../core/src/export.cpp)). That is the same COM imbalance that crashed Studio, so it could affect Premiere's export thread. Now each encoder's whole lifetime (open, encode, flush, free) runs on its chain's worker thread; `export_begin` still waits for the open and reports its error as before. A new test drives an `h264_mf` export from an STA thread and checks the thread is still STA afterwards; it fails on the old code.
