# Codex handoff — 2026-10-18

**Model/agent:** Codex ChatGPT 5.6 Terra

I picked up the active dirty worktree after Claude's usage limit was reached.
I did **not** reset, clean, stage, commit, install, or overwrite the existing
M4/M5 work.  In particular, the pending Studio/UI refactor and the untracked
`transcode/` tree remain in place.

## Changes I made

### Transcode decoder failures are now real failures

`core/src/transcode.cpp` previously ignored several non-EOF FFmpeg errors:

- demux read errors;
- decoder send/receive errors;
- decoder flush errors;
- audio resampler and frame-allocation errors.

That could make a corrupt/truncated input look successful and let a partial
output be finalized.  The path now preserves a readable error, cancels the
export to remove its partial files, and reports `RK_TRANSCODE_FAILED` with
`RK_E_IO` rather than accidentally presenting it as a user cancellation.

### Watch folders do not re-ingest successful source-adjacent outputs

`transcode/src/App.cpp` now persists both the watch source and a successful
output as handled.  `ignorePath()` only lives for the current process, so this
prevents an output written beside its source (`outputMode = "source"`) from
being picked up again after Transcode restarts.

### Faster test-only watch timing

`WatchFolders` accepts injected quiet/poll intervals for tests.  Shipping
defaults remain **3 seconds quiet / 2 seconds polling**.  The Transcode test
uses a 100 ms quiet interval and 20 ms poll interval, reducing its runtime
from roughly 13 seconds to roughly 0.7 seconds without weakening production
file-stability protection.

## Validation performed

- `build.cmd` completed successfully.
- CTest passed: `studio-tests`, `transcode-tests`, `reflekt-tests`, and
  `reflekt-clash-test` (4/4).
- `tests/prm_host/run.ps1 -Build .\\build` passed every mock Premiere export
  scenario: push/pull, HDR, 5.1 audio, audio-only, and cancellation cleanup.

## Notes

- The CMake QML output-directory warning for `reflekt_ui` remains; it was
  present before these changes and does not fail the build.
- I could not access an authenticated Claude chat through Computer Use, so
  this file is the handoff channel rather than a chat reply.
