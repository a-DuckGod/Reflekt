// Post-processing: run a user command after a successful export.
//
// A scene can come from anyone (import, library, a colleague), so a command in
// a scene is not trusted just because it's there. The core only runs commands
// approved on this PC, recorded in <store>/trusted-commands.json. Reflekt
// Studio approves a command when the user types it, and asks before approving
// one that arrived inside an imported scene.
#pragma once

#include "scene.h"
#include "tokens.h"

#include <filesystem>
#include <string>

struct rk_context;

namespace rk {

bool is_command_trusted(const std::filesystem::path& store, const std::string& command, const std::string& working_dir);
bool set_command_trusted(const std::filesystem::path& store, const std::string& command, const std::string& working_dir,
                         bool trusted, std::string& err);

// Expands tokens, starts the process with a hidden window and, when the node asks
// for it, waits (up to timeoutSeconds, default 600) and logs its output and exit
// code. Never fails the export: problems are logged as warnings.
void run_postprocess(rk_context* ctx, const Node& node, const TokenContext& tc);

}  // namespace rk
