#pragma once

class QWindow;

namespace studio {
// Windows 11 Mica backdrop behind a transparent Qt Quick window.
// Returns false (and changes nothing) on older Windows or when DWM refuses.
bool enableMica(QWindow* window, bool dark);
void setDarkTitleBar(QWindow* window, bool dark);
}  // namespace studio
