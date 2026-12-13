// The Reflekt output module's options dialog in After Effects (Format Options…): pick a
// scene, see what it writes, open it in Reflekt Studio. Plain Win32, no SDK.
#pragma once

#include "ae_bridge.h"

namespace rfx::ae {

// Modal over `parent` (AE's main window). True on OK, with `opts` holding the picked scene's
// id and a copy of it as it is in the store now.
bool options_dialog(void* parent_hwnd, Options& opts);

}  // namespace rfx::ae
