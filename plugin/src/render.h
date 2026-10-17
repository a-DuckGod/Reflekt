#pragma once

#include "host.h"

namespace rfx {

// exSelExport and exSelExport2 (identical apart from the LUT, which rec2 carries).
prMALError do_export(Instance& in, exDoExportRec2* rec, bool has_lut);

}  // namespace rfx
