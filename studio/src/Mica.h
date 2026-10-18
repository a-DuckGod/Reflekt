// Native window helpers (Windows): Mica title bar, dark title bar, foreground.
#pragma once

class QWindow;

namespace studio {
// Windows 11 22H2+ Mica backdrop on the title bar (the content stays solid).
// Returns false (and changes nothing) on older Windows or when DWM refuses.
bool enableMica(QWindow* window, bool dark);
void setDarkTitleBar(QWindow* window, bool dark);

// Single-instance hand-off: the launching process (in front, e.g. Premiere's
// button or Explorer) lets the running instance take the foreground...
void allowOtherProcessToComeForward();
// ...which then restores and activates its window.
void bringToFront(QWindow* window);
}  // namespace studio
