#pragma once

#include "host.h"

namespace rfx {

prMALError generate_default_params(Instance& in, exGenerateDefaultParamRec* rec);
prMALError post_process_params(Instance& in, exPostProcessParamsRec* rec);
prMALError validate_param_changed(Instance& in, exParamChangedRec* rec);
prMALError param_button(Instance& in, exParamButtonRec* rec);
prMALError param_summary(Instance& in, exParamSummaryRec* rec);
prMALError file_extension(Instance& in, exQueryExportFileExtensionRec* rec);
prMALError query_output_settings(Instance& in, exQueryOutputSettingsRec* rec);
prMALError validate_output_settings(Instance& in, exValidateOutputSettingsRec* rec);
prMALError query_color_space(Instance& in, exQueryExportColorSpaceRec* rec);

// The scene JSON an export of this instance will use (snapshot, else the store copy).
std::string effective_scene_json(Instance& in, csSDK_uint32 exID);

}  // namespace rfx
