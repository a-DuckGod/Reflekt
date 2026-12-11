#include "ffload.h"

#include "util.h"

#ifdef _WIN32
#include <windows.h>
#include <delayimp.h>
#else
#include <dlfcn.h>
#endif

#include <array>
#include <filesystem>
#include <mutex>

extern "C" {
#include <libavfilter/avfilter.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#include <libavutil/avutil.h>
}

namespace rk {

namespace {

// Load order matters: each DLL's own imports are resolved from the same folder
// (LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR), dependencies first.
// The bundled build uses private names (scripts/rename-ffmpeg.ps1) so it cannot be
// confused with any other FFmpeg in the process; a standard build the user points
// us at (e.g. their own GPL build) is accepted too, without that protection.
#ifdef _WIN32
struct LibNames {
    const wchar_t* priv;
    const wchar_t* standard;
};
constexpr std::array<LibNames, 6> kLibs = {{{L"rkutil-", L"avutil-"},
                                           {L"rkresample-", L"swresample-"},
                                           {L"rkscale-", L"swscale-"},
                                           {L"rkcodec-", L"avcodec-"},
                                           {L"rkformat-", L"avformat-"},
                                           {L"rkfilter-", L"avfilter-"}}};
#endif
constexpr unsigned kAvcodecMajor = 62;

std::mutex g_mu;
FfmpegInfo g_info;
#ifdef _WIN32
HMODULE g_modules[kLibs.size()] = {};

std::filesystem::path find_dll(const std::filesystem::path& dir, const wchar_t* prefix) {
    std::error_code ec;
    for (auto& e : std::filesystem::directory_iterator(dir, ec)) {
        auto name = e.path().filename().wstring();
        if (name.rfind(prefix, 0) == 0 && e.path().extension() == L".dll") return e.path();
    }
    return {};
}

bool starts_with_i(const std::string& s, const wchar_t* prefix) {
    std::string p = narrow(prefix);
    return s.size() >= p.size() && _strnicmp(s.c_str(), p.c_str(), p.size()) == 0;
}

// Delay-load hook: reflekt_core's FFmpeg imports are bound by *role* to the exact
// modules we loaded above (whatever their file names), never to a same-named DLL
// another plug-in put in the process first.
FARPROC WINAPI delay_hook(unsigned notify, PDelayLoadInfo info) {
    if (notify != dliNotePreLoadLibrary || !info || !info->szDll) return nullptr;
    std::string want = info->szDll;
    for (size_t i = 0; i < kLibs.size(); ++i)
        if (g_modules[i] && (starts_with_i(want, kLibs[i].priv) || starts_with_i(want, kLibs[i].standard)))
            return reinterpret_cast<FARPROC>(g_modules[i]);
    return nullptr;
}
#endif

}  // namespace

#ifdef _WIN32
std::wstring module_dir() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&module_dir), &self);
    // Grow the buffer until the path fits: installs under long paths go past MAX_PATH.
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(self, path.data(), (DWORD)path.size());
        if (n == 0) return {};
        if (n < path.size()) {
            path.resize(n);
            break;
        }
        path.resize(path.size() * 2);
    }
    return std::filesystem::path(path).parent_path().wstring();
}

std::string load_ffmpeg(const std::string& explicit_dir, FfmpegInfo& out) {
    std::lock_guard lk(g_mu);
    if (g_info.loaded) {
        if (!explicit_dir.empty() && std::filesystem::path(widen(explicit_dir)) != std::filesystem::path(widen(g_info.dir)))
            return "FFmpeg is already loaded from '" + g_info.dir + "' in this process, so '" + explicit_dir +
                   "' can't be used until the application restarts.";
        out = g_info;
        return {};
    }

    std::vector<std::filesystem::path> candidates;
    if (!explicit_dir.empty()) {
        candidates.push_back(widen(explicit_dir));
    } else {
        std::filesystem::path md = module_dir();
        candidates.push_back(md / L"ffmpeg");
        candidates.push_back(md);
    }

    std::string tried;
    for (auto& dir : candidates) {
        // A complete private set first, else a complete standard set; never a mix.
        std::array<std::filesystem::path, kLibs.size()> paths;
        bool all = false, private_names = false;
        for (bool priv : {true, false}) {
            all = true;
            for (size_t i = 0; i < kLibs.size(); ++i) {
                paths[i] = find_dll(dir, priv ? kLibs[i].priv : kLibs[i].standard);
                if (paths[i].empty()) { all = false; break; }
            }
            if (all) { private_names = priv; break; }
        }
        tried += "\n  " + narrow(dir.wstring()) + (all ? "" : "  (incomplete)");
        if (!all) continue;
        if (!private_names)
            tried += "  (standard DLL names: may clash with another FFmpeg in this process)";

        bool ok = true;
        for (size_t i = 0; i < kLibs.size() && ok; ++i) {
            g_modules[i] = LoadLibraryExW(paths[i].c_str(), nullptr,
                                          LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!g_modules[i]) {
                DWORD e = GetLastError();
                tried += "  (failed to load " + narrow(paths[i].filename().wstring()) + ", error " + std::to_string(e) + ")";
                ok = false;
            }
        }
        if (!ok) {
            for (auto& m : g_modules) if (m) { FreeLibrary(m); m = nullptr; }
            continue;
        }

        // Check the ABI through GetProcAddress first, so a wrong major never binds
        // through the delay-load thunks.
        using VerFn = unsigned (*)();
        auto ver = reinterpret_cast<VerFn>(GetProcAddress(g_modules[3], "avcodec_version"));
        unsigned major = ver ? AV_VERSION_MAJOR(ver()) : 0;
        if (major != kAvcodecMajor) {
            for (auto& m : g_modules) if (m) { FreeLibrary(m); m = nullptr; }
            return "Wrong FFmpeg version in '" + narrow(dir.wstring()) + "': libavcodec " + std::to_string(major) +
                   ", Reflekt needs " + std::to_string(kAvcodecMajor) + " (FFmpeg 8.x shared build).";
        }

        FfmpegInfo info;
        info.loaded = true;
        info.dir = narrow(dir.wstring());
        info.privateNames = private_names;
        info.version = av_version_info();
        info.license = avcodec_license();
        info.configuration = avcodec_configuration();
        info.avcodec = avcodec_version();
        info.avformat = avformat_version();
        info.avfilter = avfilter_version();
        info.avutil = avutil_version();
        info.swscale = swscale_version();
        info.swresample = swresample_version();
        info.gpl = info.license.find("GPL") != std::string::npos && info.license.find("LGPL") == std::string::npos;
        info.nonfree = info.license.find("nonfree") != std::string::npos;
        g_info = info;
        out = info;
        return {};
    }
    return "FFmpeg libraries not found. Reflekt needs an FFmpeg 8.x *shared* build "
           "(avcodec-62.dll, avformat-62.dll, ...). Looked in:" + tried;
}
#else
// POSIX (the sanitizer builds): FFmpeg is linked the usual way, so there is nothing to load,
// only the version to check.
std::wstring module_dir() {
    Dl_info info{};
    if (dladdr(reinterpret_cast<void*>(&module_dir), &info) && info.dli_fname)
        return std::filesystem::absolute(std::filesystem::path(info.dli_fname)).parent_path().wstring();
    return {};
}

std::string load_ffmpeg(const std::string&, FfmpegInfo& out) {
    std::lock_guard lk(g_mu);
    if (!g_info.loaded) {
        if (AV_VERSION_MAJOR(avcodec_version()) != kAvcodecMajor)
            return "Wrong FFmpeg version: libavcodec " + std::to_string(AV_VERSION_MAJOR(avcodec_version())) + ", Reflekt needs " +
                   std::to_string(kAvcodecMajor) + " (FFmpeg 8.x).";
        FfmpegInfo info;
        info.loaded = true;
        info.dir = "(linked)";
        info.version = av_version_info();
        info.license = avcodec_license();
        info.configuration = avcodec_configuration();
        info.avcodec = avcodec_version();
        info.avformat = avformat_version();
        info.avfilter = avfilter_version();
        info.avutil = avutil_version();
        info.swscale = swscale_version();
        info.swresample = swresample_version();
        info.gpl = info.license.find("GPL") != std::string::npos && info.license.find("LGPL") == std::string::npos;
        info.nonfree = info.license.find("nonfree") != std::string::npos;
        g_info = info;
    }
    out = g_info;
    return {};
}
#endif

}  // namespace rk

#ifdef _WIN32
extern "C" const PfnDliHook __pfnDliNotifyHook2 = rk::delay_hook;
#endif
