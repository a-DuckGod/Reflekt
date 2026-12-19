#include "host.h"

#include <reflekt/product_config.h>

#include <windows.h>
#include <shlobj.h>
#undef ReportEvent  // windows.h macro would rename PrSDKExporterUtilitySuite::ReportEvent

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

namespace rfx {

namespace fs = std::filesystem;

// ---------------------------------------------------------------- strings

std::u16string to_u16(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::u16string w(n, u'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), reinterpret_cast<wchar_t*>(w.data()), n);
    return w;
}

std::string from_u16(const prUTF16Char* s) {
    if (!s) return {};
    auto* w = reinterpret_cast<const wchar_t*>(s);
    int len = (int)wcslen(w);
    int n = WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, len, out.data(), n, nullptr, nullptr);
    return out;
}

void copy_u16(const std::string& utf8, prUTF16Char* dst, size_t cap) {
    if (!dst || cap == 0) return;
    std::u16string w = to_u16(utf8);
    size_t n = std::min(w.size(), cap - 1);
    if (n < w.size() && n > 0 && w[n - 1] >= 0xD800 && w[n - 1] <= 0xDBFF) --n;  // don't split a surrogate pair
    memcpy(dst, w.data(), n * sizeof(char16_t));
    dst[n] = 0;
}

namespace {
// The full path of a loaded module (nullptr: the host exe). Grows the buffer, so installs
// under long paths (past MAX_PATH) still resolve.
std::wstring module_path(HMODULE m) {
    std::wstring p(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(m, p.data(), (DWORD)p.size());
        if (n == 0) return {};
        if (n < p.size()) {
            p.resize(n);
            return p;
        }
        p.resize(p.size() * 2);
    }
}
}  // namespace

std::wstring module_dir() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&module_dir), &self);
    return fs::path(module_path(self)).parent_path().wstring();
}

namespace {
std::string narrow(const std::wstring& w) { return from_u16(reinterpret_cast<const prUTF16Char*>(w.c_str())); }
std::wstring widen(const std::string& s) {
    auto u = to_u16(s);
    return std::wstring(u.begin(), u.end());
}

std::wstring reg_install_dir() {
    std::wstring key = widen(REFLEKT_REGISTRY_KEY);
    DWORD size = 0;  // bytes, including the terminator
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"InstallDir", RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS ||
        size < sizeof(wchar_t))
        return {};
    std::wstring buf(size / sizeof(wchar_t), L'\0');
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"InstallDir", RRF_RT_REG_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS)
        return {};
    buf.resize(wcsnlen(buf.c_str(), buf.size()));
    return buf;
}

std::string host_name() { return narrow(fs::path(module_path(nullptr)).stem().wstring()); }

// An environment variable of any length; empty when unset.
std::wstring env_var(const wchar_t* name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);  // size including the terminator
    if (n == 0) return {};
    std::wstring v(n, L'\0');
    n = GetEnvironmentVariableW(name, v.data(), (DWORD)v.size());
    if (n == 0 || n >= v.size()) return {};
    v.resize(n);
    return v;
}
}  // namespace

// ---------------------------------------------------------------- core

std::wstring core_dir() {
    if (std::wstring env = env_var(L"REFLEKT_CORE_DIR"); !env.empty()) return env;
    std::wstring reg = reg_install_dir();
    if (!reg.empty()) return reg + L"\\bin";
    PWSTR pf = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &pf))) out = std::wstring(pf) + L"\\" + widen(REFLEKT_INSTALL_DIR_NAME) + L"\\bin";
    CoTaskMemFree(pf);
    return out;
}

void Core::log(rk_log_level l, const std::string& m) const {
    if (ctx) api.rk_context_log(ctx, l, m.c_str());
}

Core& core() {
    static Core c;
    static std::once_flag once;
    std::call_once(once, [] {
        std::wstring dir = core_dir();
        if (!c.api.load(dir)) {
            c.error = c.api.error + " (" + narrow(dir) + "). Reinstall Reflekt.";
            return;
        }
        rk_context_desc d{};
        d.struct_size = sizeof d;
        d.abi_version = RK_ABI_VERSION;
        std::string host = host_name();
        d.host_name = host.c_str();
        // Test hook: point the plug-in at a private preset store.
        std::string store_utf8;
        if (std::wstring store = env_var(L"REFLEKT_STORE_DIR"); !store.empty()) {
            store_utf8 = narrow(store);
            d.store_dir = store_utf8.c_str();
        }
        d.log_level = RK_LOG_INFO;
        d.log_to_file = 1;
        d.log_retention_days = 14;
        rk_context* ctx = nullptr;
        if (c.api.rk_context_create(&d, &ctx) != RK_OK) {
            c.error = ctx ? c.api.rk_context_last_error(ctx) : "cannot start the Reflekt core";
            c.api.rk_context_destroy(ctx);
            return;
        }
        c.ctx = ctx;
        c.log(RK_LOG_INFO, "Reflekt exporter loaded in " + host + " from " + narrow(module_dir()) + ", core " + narrow(dir));
    });
    return c;
}

// ---------------------------------------------------------------- scenes

csSDK_int32 scene_value(const std::string& id) {
    uint32_t h = 2166136261u;
    for (unsigned char ch : id) h = (h ^ ch) * 16777619u;
    h &= 0x7fffffff;
    return h == 0 ? 1 : (csSDK_int32)h;
}

namespace {
std::mutex g_scene_mu;
std::vector<SceneEntry> g_scenes;
std::atomic<bool> g_dirty{true};
std::chrono::steady_clock::time_point g_last_scan{};
std::once_flag g_watch_once;

std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// Marks the list dirty whenever anything in <store>\scenes changes, so the next
// selector call shows edits made in Reflekt Studio (or another Premiere).
void start_watcher(const fs::path& scenes_dir) {
    std::thread([scenes_dir] {
        std::error_code ec;
        fs::create_directories(scenes_dir, ec);
        HANDLE h = FindFirstChangeNotificationW(scenes_dir.c_str(), FALSE,
                                                FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);
        if (h == INVALID_HANDLE_VALUE) return;
        while (WaitForSingleObject(h, INFINITE) == WAIT_OBJECT_0) {
            g_dirty = true;
            if (!FindNextChangeNotification(h)) break;
        }
        FindCloseChangeNotification(h);
    }).detach();
}

// Built-in scenes (<install>\library\*.json) are offered to the store once each per
// process start: new ones appear after an update, edited or deleted ones are left alone.
std::once_flag g_library_once;
void sync_library(Core& c) {
    fs::path lib = fs::path(core_dir()).parent_path() / L"library";
    int n = c.api.rk_store_sync_library(c.ctx, narrow(lib.wstring()).c_str());
    if (n > 0) c.log(RK_LOG_INFO, "added " + std::to_string(n) + " built-in scene(s) from " + narrow(lib.wstring()));
}
}  // namespace

void invalidate_scenes() { g_dirty = true; }

std::vector<SceneEntry> scenes() {
    Core& c = core();
    if (!c.ok()) return {};
    std::call_once(g_watch_once, [&] { start_watcher(fs::path(widen(c.api.rk_store_dir(c.ctx))) / L"scenes"); });
    std::lock_guard lk(g_scene_mu);
    // Rescan when the folder watcher saw a change, when asked to (Refresh), or when the
    // list is more than 2 s old. The watcher alone can miss a file written while it is
    // being armed, and some hosts (AME) disable our Refresh button.
    auto now = std::chrono::steady_clock::now();
    bool stale = now - g_last_scan > std::chrono::seconds(2);
    if (!g_dirty.exchange(false) && !stale) return g_scenes;
    g_last_scan = now;
    std::call_once(g_library_once, [&] { sync_library(c); });
    json list = json::parse(c.api.rk_store_list_json(c.ctx), nullptr, false);
    std::vector<SceneEntry> fresh;
    if (list.is_array())
        for (auto& j : list) {
            if (!j.is_object()) continue;
            SceneEntry e;
            e.id = j.value("id", "");
            e.name = j.value("name", e.id);
            e.path = j.value("path", "");
            e.revision = j.value("revision", 0LL);
            e.value = scene_value(e.id);
            if (!e.id.empty()) fresh.push_back(e);
        }
    std::sort(fresh.begin(), fresh.end(), [](auto& a, auto& b) { return a.name < b.name; });
    // The list is read again every couple of seconds while the export settings are open; log it
    // only when it changed, so the log isn't filled with the same line.
    auto same = [](const SceneEntry& a, const SceneEntry& b) { return a.id == b.id && a.name == b.name && a.path == b.path && a.revision == b.revision; };
    const bool changed = !std::equal(fresh.begin(), fresh.end(), g_scenes.begin(), g_scenes.end(), same);
    g_scenes = std::move(fresh);
    if (changed) {
        std::string names;
        for (auto& s : g_scenes) names += (names.empty() ? "" : ", ") + s.name + " (rev " + std::to_string(s.revision) + ")";
        c.log(RK_LOG_INFO, "scene store rescanned: " + std::to_string(g_scenes.size()) + " scene(s): " + names);
    }
    return g_scenes;
}

std::string read_scene_json(const std::string& id) {
    for (auto& s : scenes())
        if (s.id == id) return read_file(fs::path(widen(s.path)));
    return {};
}

SceneInfo inspect(const std::string& scene_json) {
    SceneInfo si;
    Core& c = core();
    if (!c.ok() || scene_json.empty()) return si;
    rk_scene* sc = nullptr;
    if (c.api.rk_scene_load_json(c.ctx, scene_json.c_str(), &sc) != RK_OK) {
        si.firstError = c.api.rk_context_last_error(c.ctx);
        si.errors = 1;
        return si;
    }
    json doc = json::parse(scene_json, nullptr, false);
    si.valid = true;
    if (doc.is_object()) {
        si.id = doc.value("id", "");
        si.name = doc.value("name", "");
        si.revision = doc.value("revision", 0LL);
    }
    si.summary = c.api.rk_scene_summary(sc);
    si.extension = c.api.rk_scene_primary_extension(sc);
    si.hints = json::parse(c.api.rk_scene_host_hints_json(sc), nullptr, false);
    // Callers read hints["video"].value(...), which throws on anything but an object: the core
    // answers "{}" if it can't describe the scene, so fill in empty groups (their defaults apply).
    if (!si.hints.is_object()) si.hints = json::object();
    for (const char* k : {"video", "audio"})
        if (!si.hints[k].is_object()) si.hints[k] = json::object();
    json f = json::parse(c.api.rk_scene_validate_json(sc, nullptr, nullptr), nullptr, false);
    if (f.is_array())
        for (auto& x : f) {
            if (!x.is_object()) continue;
            if (x.value("severity", "") == "error") {
                if (!si.errors++) si.firstError = x.value("message", "");
            } else if (x.value("severity", "") == "warning") {
                si.warnings++;
            }
        }
    c.api.rk_scene_destroy(sc);
    return si;
}

// ---------------------------------------------------------------- instance

namespace {
template <class T>
void acquire_suite(SPBasicSuite* sp, const char* name, int version, T*& out) {
    const void* p = nullptr;
    if (sp->AcquireSuite(name, version, &p) == kSPNoError) out = static_cast<T*>(const_cast<void*>(p));
}
}  // namespace

void Instance::acquire(SPBasicSuite* basic) {
    sp = basic;
    acquire_suite(sp, kPrSDKExportParamSuite, kPrSDKExportParamSuiteVersion, params);
    acquire_suite(sp, kPrExportStdParamSuite, kPrExportStdParamSuiteVersion, stdParams);
    acquire_suite(sp, kPrSDKExportInfoSuite, kPrSDKExportInfoSuiteVersion, info);
    acquire_suite(sp, kPrSDKExportFileSuite, kPrSDKExportFileSuiteVersion, file);
    acquire_suite(sp, kPrSDKExportProgressSuite, kPrSDKExportProgressSuiteVersion, progress);
    acquire_suite(sp, kPrSDKExporterUtilitySuite, kPrSDKExporterUtilitySuiteVersion, util);
    acquire_suite(sp, kPrSDKSequenceAudioSuite, kPrSDKSequenceAudioSuiteVersion, audio);
    acquire_suite(sp, kPrSDKSequenceRenderSuite, kPrSDKSequenceRenderSuiteVersion, render);
    acquire_suite(sp, kPrSDKPPixSuite, kPrSDKPPixSuiteVersion, ppix);
    acquire_suite(sp, kPrSDKPPix2Suite, kPrSDKPPix2SuiteVersion, ppix2);
    acquire_suite(sp, kPrSDKMarkerSuite, kPrSDKMarkerSuiteVersion, markers);
    acquire_suite(sp, kPrSDKTimeSuite, kPrSDKTimeSuiteVersion, time);
    acquire_suite(sp, kPrSDKErrorSuite, kPrSDKErrorSuiteVersion3, errors);
    acquire_suite(sp, kPrSDKWindowSuite, kPrSDKWindowSuiteVersion, window);
    acquire_suite(sp, kPrSDKMemoryManagerSuite, kPrSDKMemoryManagerSuiteVersion, memory);
    acquire_suite(sp, kPrSDKStringSuite, kPrSDKStringSuiteVersion, strings);
}

void Instance::release() {
    if (!sp) return;
    auto rel = [&](void* p, const char* name, int v) { if (p) sp->ReleaseSuite(name, v); };
    rel(params, kPrSDKExportParamSuite, kPrSDKExportParamSuiteVersion);
    rel(stdParams, kPrExportStdParamSuite, kPrExportStdParamSuiteVersion);
    rel(info, kPrSDKExportInfoSuite, kPrSDKExportInfoSuiteVersion);
    rel(file, kPrSDKExportFileSuite, kPrSDKExportFileSuiteVersion);
    rel(progress, kPrSDKExportProgressSuite, kPrSDKExportProgressSuiteVersion);
    rel(util, kPrSDKExporterUtilitySuite, kPrSDKExporterUtilitySuiteVersion);
    rel(audio, kPrSDKSequenceAudioSuite, kPrSDKSequenceAudioSuiteVersion);
    rel(render, kPrSDKSequenceRenderSuite, kPrSDKSequenceRenderSuiteVersion);
    rel(ppix, kPrSDKPPixSuite, kPrSDKPPixSuiteVersion);
    rel(ppix2, kPrSDKPPix2Suite, kPrSDKPPix2SuiteVersion);
    rel(markers, kPrSDKMarkerSuite, kPrSDKMarkerSuiteVersion);
    rel(time, kPrSDKTimeSuite, kPrSDKTimeSuiteVersion);
    rel(errors, kPrSDKErrorSuite, kPrSDKErrorSuiteVersion3);
    rel(window, kPrSDKWindowSuite, kPrSDKWindowSuiteVersion);
    rel(memory, kPrSDKMemoryManagerSuite, kPrSDKMemoryManagerSuiteVersion);
    rel(strings, kPrSDKStringSuite, kPrSDKStringSuiteVersion);
    sp = nullptr;
}

std::string Instance::snapshot(csSDK_uint32 exID) const {
    if (!params) return {};
    csSDK_int32 size = 0;
    if (params->GetArbData(exID, 0, kSnapshotParam, &size, nullptr) != malNoError || size <= 0) return {};
    std::string s((size_t)size, '\0');
    if (params->GetArbData(exID, 0, kSnapshotParam, &size, s.data()) != malNoError) return {};
    while (!s.empty() && s.back() == '\0') s.pop_back();
    return s;
}

void Instance::set_snapshot(csSDK_uint32 exID, const std::string& scene_json) const {
    if (!params) return;
    invalidate_inspect_cache();
    std::string buf = scene_json;
    buf.push_back('\0');
    params->SetArbData(exID, 0, kSnapshotParam, (csSDK_int32)buf.size(), buf.data());
}

SceneInfo Instance::inspect_cached(const std::string& scene_json) const {
    {
        std::lock_guard lk(inspect_mu);
        if (!scene_json.empty() && scene_json == cached_inspect_json) return cached_inspect_info;
    }
    SceneInfo si = inspect(scene_json);
    std::lock_guard lk(inspect_mu);
    cached_inspect_json = scene_json;
    cached_inspect_info = si;
    return si;
}

void Instance::invalidate_inspect_cache() const {
    std::lock_guard lk(inspect_mu);
    cached_inspect_json.clear();
}

void Instance::report(csSDK_uint32 exID, csSDK_uint32 type, const std::string& title, const std::string& text) const {
    std::u16string t = to_u16(title), d = to_u16(text);
    // ReportEvent lands in the AME queue log; the Error Suite string is what Premiere shows
    // when the selector returns exportReturn_ErrLastErrorSet.
    if (util)
        util->ReportEvent(exID, type, reinterpret_cast<const prUTF16Char*>(t.c_str()), reinterpret_cast<const prUTF16Char*>(d.c_str()));
    if (errors)
        errors->SetEventStringUnicode(type, const_cast<prUTF16Char*>(reinterpret_cast<const prUTF16Char*>(t.c_str())),
                                      const_cast<prUTF16Char*>(reinterpret_cast<const prUTF16Char*>(d.c_str())));
    core().log(type == PrSDKErrorSuite3::kEventTypeError ? RK_LOG_ERROR : RK_LOG_WARN, title + ": " + text);
}

}  // namespace rfx
