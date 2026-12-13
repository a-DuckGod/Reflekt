#include "ae_host.h"

#include <reflekt/product_config.h>

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

namespace rfx::ae {

namespace fs = std::filesystem;

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

namespace {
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

std::wstring env_var(const wchar_t* name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0) return {};
    std::wstring v(n, L'\0');
    n = GetEnvironmentVariableW(name, v.data(), (DWORD)v.size());
    if (n == 0 || n >= v.size()) return {};
    v.resize(n);
    return v;
}

std::wstring reg_install_dir() {
    std::wstring key = widen(REFLEKT_REGISTRY_KEY);
    DWORD size = 0;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"InstallDir", RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS ||
        size < sizeof(wchar_t))
        return {};
    std::wstring buf(size / sizeof(wchar_t), L'\0');
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"InstallDir", RRF_RT_REG_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS)
        return {};
    buf.resize(wcsnlen(buf.c_str(), buf.size()));
    return buf;
}

std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
}  // namespace

std::wstring core_dir() {
    if (std::wstring env = env_var(L"REFLEKT_CORE_DIR"); !env.empty()) return env;
    if (std::wstring reg = reg_install_dir(); !reg.empty()) return reg + L"\\bin";
    PWSTR pf = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &pf)))
        out = std::wstring(pf) + L"\\" + widen(REFLEKT_INSTALL_DIR_NAME) + L"\\bin";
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
        std::string host = narrow(fs::path(module_path(nullptr)).stem().wstring());  // AfterFX, aerender
        d.host_name = host.c_str();
        std::string store_utf8;
        if (std::wstring store = env_var(L"REFLEKT_STORE_DIR"); !store.empty()) {  // test hook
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
        // Built-in scenes, as the Premiere plug-in offers them.
        fs::path lib = fs::path(dir).parent_path() / L"library";
        c.api.rk_store_sync_library(ctx, narrow(lib.wstring()).c_str());
        c.log(RK_LOG_INFO, "Reflekt output module loaded in " + host + ", core " + narrow(dir));
    });
    return c;
}

std::vector<SceneEntry> scenes() {
    std::vector<SceneEntry> out;
    Core& c = core();
    if (!c.ok()) return out;
    json list = json::parse(c.api.rk_store_list_json(c.ctx), nullptr, false);
    if (list.is_array())
        for (auto& j : list) {
            if (!j.is_object()) continue;
            SceneEntry e{j.value("id", ""), j.value("name", ""), j.value("path", "")};
            if (e.name.empty()) e.name = e.id;
            if (!e.id.empty()) out.push_back(std::move(e));
        }
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.name < b.name; });
    return out;
}

std::string read_scene_json(const std::string& id) {
    for (auto& s : scenes())
        if (s.id == id) return read_file(fs::path(widen(s.path)));
    return {};
}

bool SceneInfo::video_used() const { return hints["video"].value("used", true); }
bool SceneInfo::audio_used() const { return hints["audio"].value("used", false); }
bool SceneInfo::deep() const { return hints["video"].value("deepColor", false); }
bool SceneInfo::alpha() const { return hints["video"].value("alpha", false); }
std::string SceneInfo::hdr() const { return hints["video"].value("hdr", "none"); }

SceneInfo inspect(const std::string& scene_json) {
    SceneInfo si;
    for (const char* k : {"video", "audio"}) si.hints[k] = json::object();
    Core& c = core();
    if (!c.ok()) {
        si.firstError = c.error;
        si.errors = 1;
        return si;
    }
    if (scene_json.empty()) return si;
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
    }
    si.summary = c.api.rk_scene_summary(sc);
    si.extension = c.api.rk_scene_primary_extension(sc);
    json h = json::parse(c.api.rk_scene_host_hints_json(sc), nullptr, false);
    if (h.is_object()) si.hints = h;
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

void open_in_studio(void* parent, const std::string& scene_id) {
    HWND hwnd = static_cast<HWND>(parent);
    fs::path studio = fs::path(core_dir()) / L"ReflektStudio.exe";
    std::error_code ec;
    if (fs::exists(studio, ec)) {
        std::wstring args = scene_id.empty() ? std::wstring() : L"--scene " + widen(scene_id);
        AllowSetForegroundWindow(ASFW_ANY);
        ShellExecuteW(hwnd, L"open", studio.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
        return;
    }
    for (auto& s : scenes())
        if (s.id == scene_id)
            ShellExecuteW(hwnd, L"open", L"notepad.exe", (L"\"" + widen(s.path) + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}

}  // namespace rfx::ae
