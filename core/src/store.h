// Shared preset store (%LOCALAPPDATA%\Reflekt): atomic writes with optimistic
// concurrency so the editor and the plug-in never clobber each other.
#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace rk {

std::filesystem::path default_store_dir();
std::filesystem::path scene_path(const std::filesystem::path& store, const std::string& id);

std::optional<std::string> read_text_file(const std::filesystem::path& p);
// Write to a temp file in the same folder, flush, then atomically replace.
bool write_file_atomic(const std::filesystem::path& p, const std::string& data, std::string& err);

// Validates id, checks expected_revision (if > 0), bumps revision + modifiedAt, saves,
// and copies the previous version into history/<id>/<revision>.json.
bool save_scene(const std::filesystem::path& store, const std::string& utf8_json, long long expected_revision,
                long long& out_revision, std::string& err);

std::string list_scenes_json(const std::filesystem::path& store);

// Offers each built-in scene in library_dir to the store exactly once (by id):
// added if the store doesn't have it, never overwritten, and not re-added after
// the user deleted it (offered ids are recorded in <store>/library-offered.json).
// Returns the number of scenes added.
int sync_library(const std::filesystem::path& store, const std::filesystem::path& library_dir, std::string& err);

}  // namespace rk
