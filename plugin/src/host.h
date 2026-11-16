// Process-wide state of the Reflekt exporter inside Premiere / AME / PProHeadless:
// the dynamically loaded core, the scene list from the shared store, and the
// per-instance record holding acquired SDK suites.
#pragma once

#include <PrSDKAudioSuite.h>
#include <PrSDKErrorSuite.h>
#include <PrSDKExport.h>
#include <PrSDKExportFileSuite.h>
#include <PrSDKExportInfoSuite.h>
#include <PrSDKExportParamSuite.h>
#include <PrSDKExportProgressSuite.h>
#include <PrSDKExportStdParamSuite.h>
#include <PrSDKExporterUtilitySuite.h>
#include <PrSDKMarkerSuite.h>
#include <PrSDKMemoryManagerSuite.h>
#include <PrSDKPPix2Suite.h>
#include <PrSDKPPixSuite.h>
#include <PrSDKSequenceAudioSuite.h>
#include <PrSDKSequenceRenderSuite.h>
#include <PrSDKStringSuite.h>
#include <PrSDKTimeSuite.h>
#include <PrSDKWindowSuite.h>
#include <SPBasic.h>

#include <reflekt/reflekt_loader.h>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace rfx {

using json = nlohmann::json;

// ---- parameter identifiers (stable: they are saved in .epr presets / AME queues) ----
inline constexpr const char* kTabGroup = "RFLKTab";
inline constexpr const char* kSceneGroup = "RFLKSceneGroup";
inline constexpr const char* kSceneParam = "RFLKScene";
inline constexpr const char* kSummaryParam = "RFLKSummary";
inline constexpr const char* kOpenStudioParam = "RFLKOpenStudio";
inline constexpr const char* kRefreshParam = "RFLKRefresh";
inline constexpr const char* kSnapshotParam = "RFLKSnapshot";  // hidden button; arbData = scene JSON
inline constexpr csSDK_int32 kParamsVersion = 1;

// ---- strings ----
std::u16string to_u16(const std::string& utf8);
std::string from_u16(const prUTF16Char* s);
void copy_u16(const std::string& utf8, prUTF16Char* dst, size_t cap);  // cap in elements
std::wstring module_dir();  // folder of Reflekt.prm

// ---- the core ----
struct Core {
    rkload::Api api;
    rk_context* ctx = nullptr;
    std::string error;  // why the core is unavailable (shown in the UI)
    bool ok() const { return ctx != nullptr; }
    void log(rk_log_level l, const std::string& m) const;
};
Core& core();  // loads on first use; never throws

// Where reflekt_core.dll lives: %REFLEKT_CORE_DIR%, HKLM\<key>\InstallDir\bin, %ProgramFiles%\Reflekt\bin.
std::wstring core_dir();

// ---- scenes in the shared store ----
struct SceneEntry {
    std::string id, name, path;
    long long revision = 0;
    csSDK_int32 value = 0;  // stable dropdown value derived from the id
};
csSDK_int32 scene_value(const std::string& id);  // 31-bit FNV-1a, never 0
// Current list (re-read when the store folder changed; seeds the built-in library on first run).
std::vector<SceneEntry> scenes();
void invalidate_scenes();  // next scenes() call rescans the store
std::string read_scene_json(const std::string& id);  // "" if missing

// Snapshot helpers: everything the UI shows about one scene JSON.
struct SceneInfo {
    bool valid = false;
    std::string id, name, summary, extension = "mp4", firstError;
    long long revision = 0;
    int errors = 0, warnings = 0;
    json hints;  // rk_scene_host_hints_json
};
SceneInfo inspect(const std::string& scene_json);

// ---- per exporter instance ----
struct Instance {
    SPBasicSuite* sp = nullptr;
    PrSDKExportParamSuite* params = nullptr;
    PrSDKExportStdParamSuite* stdParams = nullptr;
    PrSDKExportInfoSuite* info = nullptr;
    PrSDKExportFileSuite* file = nullptr;
    PrSDKExportProgressSuite* progress = nullptr;
    PrSDKExporterUtilitySuite* util = nullptr;
    PrSDKSequenceAudioSuite* audio = nullptr;
    PrSDKSequenceRenderSuite* render = nullptr;
    PrSDKPPixSuite* ppix = nullptr;
    PrSDKPPix2Suite* ppix2 = nullptr;
    PrSDKMarkerSuite* markers = nullptr;
    PrSDKTimeSuite* time = nullptr;
    PrSDKErrorSuite3* errors = nullptr;
    PrSDKWindowSuite* window = nullptr;
    PrSDKMemoryManagerSuite* memory = nullptr;
    PrSDKStringSuite* strings = nullptr;

    csSDK_int32 sourceChannelType = kPrAudioChannelType_Stereo;

    void acquire(SPBasicSuite* basic);
    void release();

    // Reads the hidden snapshot (scene JSON stored with the export settings).
    std::string snapshot(csSDK_uint32 exID) const;
    void set_snapshot(csSDK_uint32 exID, const std::string& scene_json) const;
    SceneInfo inspect_cached(const std::string& scene_json) const;
    void invalidate_inspect_cache() const;

    mutable std::mutex inspect_mu;
    mutable std::string cached_inspect_json;
    mutable SceneInfo cached_inspect_info;
    // Shows an error/warning in Premiere's / AME's UI and log.
    void report(csSDK_uint32 exID, csSDK_uint32 type, const std::string& title, const std::string& text) const;
};

}  // namespace rfx
