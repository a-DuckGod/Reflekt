/*
 * reflekt_loader.h — load reflekt_core at runtime from an explicit folder.
 *
 * Host plug-ins live inside other applications (Premiere, AME, AE, ...). They
 * must not rely on the DLL search path, so they bind to reflekt_core with
 * LoadLibraryExW(full path) + GetProcAddress through this table.
 * Header-only, C++, Windows for now.
 */
#ifndef REFLEKT_LOADER_H
#define REFLEKT_LOADER_H

#define REFLEKT_CORE_STATIC  /* we only need the types, not dllimport */
#include "reflekt.h"
#undef REFLEKT_CORE_STATIC

#include <windows.h>

#include <string>

namespace rkload {

#define RK_API_LIST(X)                     \
    X(rk_context_create)                   \
    X(rk_context_destroy)                  \
    X(rk_context_last_error)               \
    X(rk_context_log)                      \
    X(rk_context_system_info_json)         \
    X(rk_context_capabilities_json)        \
    X(rk_store_list_json)                  \
    X(rk_store_save_scene_json)            \
    X(rk_store_dir)                        \
    X(rk_store_sync_library)               \
    X(rk_store_is_command_trusted)         \
    X(rk_store_set_command_trusted)        \
    X(rk_store_is_destination_trusted)     \
    X(rk_store_set_destination_trusted)    \
    X(rk_scene_load_json)                  \
    X(rk_scene_load_from_store)            \
    X(rk_scene_destroy)                    \
    X(rk_scene_to_json)                    \
    X(rk_scene_validate_json)              \
    X(rk_scene_summary)                    \
    X(rk_scene_primary_extension)          \
    X(rk_scene_host_hints_json)            \
    X(rk_export_begin)                     \
    X(rk_export_push_video)                \
    X(rk_export_push_audio)                \
    X(rk_export_finish)                    \
    X(rk_export_cancel)                    \
    X(rk_export_get_progress)              \
    X(rk_export_last_error)                \
    X(rk_export_filtergraph_description)   \
    X(rk_export_destroy)                   \
    X(rk_media_probe_json)                 \
    X(rk_transcode_start)                  \
    X(rk_transcode_get_status)             \
    X(rk_transcode_cancel)                 \
    X(rk_transcode_wait)                   \
    X(rk_transcode_last_error)             \
    X(rk_transcode_destroy)

struct Api {
#define RK_MEMBER(name) decltype(&::name) name = nullptr;
    RK_API_LIST(RK_MEMBER)
#undef RK_MEMBER
    HMODULE module = nullptr;
    std::wstring dir;
    std::string error;

    bool loaded() const { return module != nullptr; }

    // Loads <dir>\reflekt_core.dll. Its own dependencies (FFmpeg) are resolved from
    // <dir> as well, never from PATH.
    bool load(const std::wstring& core_dir) {
        if (module) return true;
        dir = core_dir;
        std::wstring path = core_dir + L"\\reflekt_core.dll";
        module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) {
            error = "cannot load reflekt_core.dll from the Reflekt folder (error " + std::to_string(GetLastError()) + ")";
            return false;
        }
#define RK_BIND(name)                                                                   \
        name = reinterpret_cast<decltype(&::name)>(GetProcAddress(module, #name));      \
        if (!name) { error = "reflekt_core.dll is missing " #name " (version mismatch)"; \
                     FreeLibrary(module); module = nullptr; return false; }
        RK_API_LIST(RK_BIND)
#undef RK_BIND
        return true;
    }
};

}  // namespace rkload

#endif /* REFLEKT_LOADER_H */
