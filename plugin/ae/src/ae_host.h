// Reflekt inside After Effects, without Adobe's SDK: the core loaded from the Reflekt folder,
// the scenes in the shared store, and opening a scene in Reflekt Studio. The Premiere
// plug-in has its own copy of this (plugin/src/host.cpp), tied to Premiere's SDK types.
#pragma once

#include <reflekt/reflekt_loader.h>

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace rfx::ae {

using json = nlohmann::json;

std::wstring widen(const std::string& utf8);
std::string narrow(const std::wstring& w);

struct Core {
    rkload::Api api;
    rk_context* ctx = nullptr;
    std::string error;  // why the core is unavailable (shown to the user)
    bool ok() const { return ctx != nullptr; }
    void log(rk_log_level l, const std::string& m) const;
};
Core& core();  // loads on first use; never throws

// Where reflekt_core.dll lives: %REFLEKT_CORE_DIR%, HKLM\<key>\InstallDir\bin, %ProgramFiles%\Reflekt\bin.
std::wstring core_dir();

struct SceneEntry {
    std::string id, name, path;
};
std::vector<SceneEntry> scenes();  // read from the store each call, sorted by name
std::string read_scene_json(const std::string& id);  // "" if missing

struct SceneInfo {
    bool valid = false;
    std::string id, name, summary, extension = "mp4", firstError;
    int errors = 0, warnings = 0;
    json hints = json::object();  // rk_scene_host_hints_json, with "video" and "audio" objects
    bool video_used() const;
    bool audio_used() const;
    bool deep() const;   // 16-bit or float
    bool alpha() const;
    std::string hdr() const;  // "none" | "pq" | "hlg"
};
SceneInfo inspect(const std::string& scene_json);

// Opens the scene in Reflekt Studio (or the scene file in Notepad if Studio isn't installed).
void open_in_studio(void* parent_hwnd, const std::string& scene_id);

}  // namespace rfx::ae
