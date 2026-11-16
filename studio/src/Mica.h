// Native window helpers (Windows): Mica title bar, dark title bar, foreground.
#pragma once

class QWindow;

namespace studio {
// Windows 11 22H2+ has the Mica system backdrop; older Windows doesn't.
bool micaSupported();
// Mica behind the whole window: title bar and, through the transparent parts of the
// content, the client area. The window needs an alpha channel for that
// (QQuickWindow::setDefaultAlphaBuffer before it is created) and a transparent colour.
// Returns false (and changes nothing) on older Windows or when DWM refuses.
bool enableMica(QWindow* window, bool dark);
// Our window draws its own title bar: give the frameless window back what a framed one has
// (taskbar minimise, Win+arrow keys, rounded corners, the system shadow).
void prepareFramelessWindow(QWindow* window);
void setDarkTitleBar(QWindow* window, bool dark);

// Single-instance hand-off: the launching process (in front, e.g. Premiere's
// button or Explorer) lets the running instance take the foreground...
void allowOtherProcessToComeForward();
// ...which then restores and activates its window.
void bringToFront(QWindow* window);
// For --measure (startup time and idle memory, printed for before/after comparisons).
double msSinceProcessStart();
double privateMemoryMb();
double workingSetMb();

}  // namespace studio
