// Reflekt as an After Effects output module: the AEGP entry point and the AEIO callbacks.
//
// This is the only part that needs Adobe's After Effects SDK, which can't be shipped or
// downloaded by GitHub's runners, so it is built on a PC that has the SDK (see
// docs/after-effects.md). Everything it calls is SDK-free and tested on GitHub:
// ae_bridge (options, time, pixels, sound, the export), ae_host (core and scenes) and
// ae_dialog (the options window).
//
// Callbacks take `auto` parameters where the SDK's exact pointer types have changed between
// SDK versions (const or not): each one is a function template whose parameters the
// function block's pointer type picks.

#include "ae_bridge.h"
#include "ae_dialog.h"
#include "ae_host.h"

#include <AEConfig.h>
#include <AE_GeneralPlug.h>
#include <AE_IO.h>
#include <AE_EffectSuites.h>
#include <AEGP_SuiteHandler.h>

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>

using namespace rfx::ae;

namespace {

AEGP_PluginID g_plugin_id = 0;

// ---------------------------------------------------------------- options in AE's handles

// The options handle holds flatten(Options) as is: it is already the flat, byte-order-fixed
// form AE saves in projects and output-module templates.
Options read_options(AEGP_SuiteHandler& s, AEIO_Handle h) {
    Options o;
    if (!h) return o;
    AEGP_MemSize size = 0;
    void* p = nullptr;
    if (s.MemorySuite()->AEGP_GetMemHandleSize(h, &size) || s.MemorySuite()->AEGP_LockMemHandle(h, &p) || !p) return o;
    if (!inflate(p, (size_t)size, o)) o = Options{};
    s.MemorySuite()->AEGP_UnlockMemHandle(h);
    return o;
}

A_Err new_options_handle(AEGP_SuiteHandler& s, const Options& o, AEIO_Handle* out) {
    std::vector<uint8_t> b = flatten(o);
    AEGP_MemHandle h = nullptr;
    A_Err err = s.MemorySuite()->AEGP_NewMemHandle(g_plugin_id, "Reflekt options", (AEGP_MemSize)b.size(), AEGP_MemFlag_CLEAR, &h);
    if (err) return err;
    void* p = nullptr;
    if ((err = s.MemorySuite()->AEGP_LockMemHandle(h, &p)) != A_Err_NONE || !p) {
        s.MemorySuite()->AEGP_FreeMemHandle(h);
        return err ? err : A_Err_ALLOC;
    }
    std::memcpy(p, b.data(), b.size());
    s.MemorySuite()->AEGP_UnlockMemHandle(h);
    *out = h;
    return A_Err_NONE;
}

Options spec_options(AEGP_SuiteHandler& s, AEIO_OutSpecH outH) {
    void* h = nullptr;
    s.IOOutSuite()->AEGP_GetOutSpecOptionsHandle(outH, &h);
    return read_options(s, static_cast<AEIO_Handle>(h));
}

void set_spec_options(AEGP_SuiteHandler& s, AEIO_OutSpecH outH, const Options& o) {
    AEIO_Handle h = nullptr;
    if (new_options_handle(s, o, &h)) return;
    void* old = nullptr;
    s.IOOutSuite()->AEGP_SetOutSpecOptionsHandle(outH, h, &old);
    if (old) s.MemorySuite()->AEGP_FreeMemHandle(static_cast<AEIO_Handle>(old));
}

// The scene a render item uses: its saved copy, or the store's if the copy is unreadable.
std::string scene_json(const Options& o) {
    if (!o.scene_json.empty()) return o.scene_json;
    return o.scene_id.empty() ? std::string() : read_scene_json(o.scene_id);
}

// AE asks for the output info whenever it redraws the render queue: remember the last answer.
SceneInfo inspect_cached(const std::string& json) {
    static std::mutex mu;
    static std::string last_json;
    static SceneInfo last;
    {
        std::lock_guard lk(mu);
        if (!json.empty() && json == last_json) return last;
    }
    SceneInfo si = inspect(json);
    std::lock_guard lk(mu);
    last_json = json;
    last = si;
    return si;
}

void report(AEGP_SuiteHandler& s, const std::string& msg) {
    // The Unicode call (UtilitySuite6, AE CC 12.0 and later): messages carry file paths and
    // scene names, and AEGP_ReportInfo's A_char text would show "Masaüstü" as mojibake.
    const std::wstring text = widen("Reflekt: " + msg);
    s.UtilitySuite()->AEGP_ReportInfoUnicode(g_plugin_id, reinterpret_cast<const A_UTF16Char*>(text.c_str()));
    if (core().ok()) core().log(RK_LOG_ERROR, msg);
}

void copy_str(char* dst, size_t cap, const std::string& s) {
    if (!cap) return;
    std::snprintf(dst, cap, "%s", s.c_str());
}

// ---------------------------------------------------------------- renders in progress

struct SceneDeleter {
    void operator()(rk_scene* s) const {
        if (s) core().api.rk_scene_destroy(s);
    }
};

struct Job {
    std::unique_ptr<rk_scene, SceneDeleter> scene;  // outlives the export (declared first)
    Export ex;
    SampleFormat sample_format = SampleFormat::F32;
    double sample_rate = 48000;
    bool have_first_frame = false;
    int64_t first_frame = 0;   // AE's first frame index: frame 0 of the file
    std::string path;
    bool reported = false;     // an error was shown already: EndAdding doesn't show it again
};

std::mutex g_jobs_mu;
// Never destroyed: a job left at exit (AE never sent EndAdding) must not call into
// reflekt_core.dll from this DLL's static destructors, which run when the core may already
// be unloaded. The death hook below ends such jobs while AE is still running.
auto& g_jobs = *new std::map<AEIO_OutSpecH, std::shared_ptr<Job>>;

std::shared_ptr<Job> job_for(AEIO_OutSpecH outH) {
    std::lock_guard lk(g_jobs_mu);
    auto it = g_jobs.find(outH);
    return it == g_jobs.end() ? nullptr : it->second;
}

CoreFns core_fns() {
    auto& a = core().api;
    CoreFns f;
    f.begin = a.rk_export_begin;
    f.push_video = a.rk_export_push_video;
    f.push_audio = a.rk_export_push_audio;
    f.finish = a.rk_export_finish;
    f.cancel = a.rk_export_cancel;
    f.last_error = a.rk_export_last_error;
    f.destroy = a.rk_export_destroy;
    f.context_last_error = a.rk_context_last_error;
    return f;
}

std::string out_path(AEGP_SuiteHandler& s, AEIO_OutSpecH outH) {
    AEGP_MemHandle pathH = nullptr;
    A_Boolean reserved = FALSE;
    if (s.IOOutSuite()->AEGP_GetOutSpecFilePath(outH, &pathH, &reserved) || !pathH) return {};
    void* p = nullptr;
    std::string path;
    if (!s.MemorySuite()->AEGP_LockMemHandle(pathH, &p) && p) {
        path = narrow(reinterpret_cast<const wchar_t*>(p));
        s.MemorySuite()->AEGP_UnlockMemHandle(pathH);
    }
    s.MemorySuite()->AEGP_FreeMemHandle(pathH);
    return path;
}

// The output module's depth (AE renders at it) to what the scene needs.
void set_depth_for_scene(AEGP_SuiteHandler& s, AEIO_OutSpecH outH, const SceneInfo& si) {
    if (!si.valid) return;
    const A_short want = (A_short)output_depth_bits(si.deep() || si.hdr() != "none", si.alpha());
    A_short now = 0;
    if (!s.IOOutSuite()->AEGP_GetOutSpecDepth(outH, &now) && now != want) s.IOOutSuite()->AEGP_SetOutSpecDepth(outH, want);
}

// ---------------------------------------------------------------- output callbacks

// Never let a C++ or AEGP_SuiteHandler exception cross into After Effects.
A_Err callback_error() noexcept {
    try {
        throw;  // called only from a callback's catch block
    } catch (A_Err e) {
        return e;
    } catch (...) {
        return A_Err_GENERIC;
    }
}

A_Err InitOutputSpec(AEIO_BasicData* bd, AEIO_OutSpecH outH, A_Boolean* user_interacted) try {
    AEGP_SuiteHandler s(bd->pica_basicP);
    *user_interacted = FALSE;
    // AE hands over the options it saved (project, template), or nothing for a new module.
    void* old = nullptr;
    Options o;
    AEIO_Handle fresh = nullptr;
    if (A_Err err = new_options_handle(s, o, &fresh)) return err;
    s.IOOutSuite()->AEGP_SetOutSpecOptionsHandle(outH, fresh, &old);
    if (old) {
        o = read_options(s, static_cast<AEIO_Handle>(old));
        s.MemorySuite()->AEGP_FreeMemHandle(static_cast<AEIO_Handle>(old));
    }
    const bool fresh_module = o.scene_id.empty();
    if (fresh_module) {  // a new output module: the first scene in the store
        auto list = scenes();
        if (!list.empty()) o = Options{list[0].id, read_scene_json(list[0].id)};
    }
    set_spec_options(s, outH, o);
    // A new module renders at the depth its scene needs, as after Format Options' OK. A saved
    // module keeps the depth the user chose.
    if (fresh_module) set_depth_for_scene(s, outH, inspect(o.scene_json));
    return A_Err_NONE;
} catch (...) {
    return callback_error();
}

A_Err GetFlatOutputOptions(AEIO_BasicData* bd, AEIO_OutSpecH outH, AEIO_Handle* flat) try {
    AEGP_SuiteHandler s(bd->pica_basicP);
    return new_options_handle(s, spec_options(s, outH), flat);
} catch (...) {
    return callback_error();
}

A_Err DisposeOutputOptions(AEIO_BasicData* bd, void* optionsPV) try {
    AEGP_SuiteHandler s(bd->pica_basicP);
    if (optionsPV) s.MemorySuite()->AEGP_FreeMemHandle(static_cast<AEIO_Handle>(optionsPV));
    return A_Err_NONE;
} catch (...) {
    return callback_error();
}

A_Err UserOptionsDialog(AEIO_BasicData* bd, AEIO_OutSpecH outH, auto /*const PF_EffectWorld* sample0*/,
                        A_Boolean* user_interacted) try {
    AEGP_SuiteHandler s(bd->pica_basicP);
    *user_interacted = FALSE;
    HWND main = nullptr;
    s.UtilitySuite()->AEGP_GetMainHWND(&main);
    // Over the Output Module Settings window that opened it, or AE's main window.
    if (HWND active = GetActiveWindow()) main = active;
    Options o = spec_options(s, outH);
    if (!options_dialog(main, o)) return A_Err_NONE;
    set_spec_options(s, outH, o);
    // The output module's depth to what the scene needs: AE renders at it.
    set_depth_for_scene(s, outH, inspect(o.scene_json));
    *user_interacted = TRUE;
    return A_Err_NONE;
} catch (...) {
    return callback_error();
}

A_Err GetOutputInfo(AEIO_BasicData* bd, AEIO_OutSpecH outH, AEIO_Verbiage* v) try {
    AEGP_SuiteHandler s(bd->pica_basicP);
    Options o = spec_options(s, outH);
    SceneInfo si = inspect_cached(scene_json(o));
    copy_str(v->type, sizeof v->type, "Reflekt");
    if (const std::string p = out_path(s, outH); !p.empty())  // the file the render will write
        copy_str(v->name, sizeof v->name,
                 narrow(std::filesystem::path(widen(with_extension(p, si.valid ? si.extension : ""))).filename().wstring()));
    if (!core().ok()) {
        copy_str(v->sub_type, sizeof v->sub_type, "Reflekt isn't installed: " + core().error);
        return A_Err_NONE;
    }
    if (!si.valid) {
        copy_str(v->sub_type, sizeof v->sub_type, "No scene: choose one in Format Options");
        return A_Err_NONE;
    }
    std::string sub = "Scene: " + (si.name.empty() ? o.scene_id : si.name) + "\n" + si.summary + "\nWrites ." + si.extension;
    if (si.errors) sub += "\nProblem: " + si.firstError;
    A_short depth = 0;
    if (!s.IOOutSuite()->AEGP_GetOutSpecDepth(outH, &depth))
        if (const std::string advice = depth_advice(depth, si.deep() || si.hdr() != "none", si.alpha()); !advice.empty())
            sub += "\n" + advice;
    copy_str(v->sub_type, sizeof v->sub_type, sub);
    return A_Err_NONE;
} catch (...) {
    return callback_error();
}

A_Err OutputInfoChanged(AEIO_BasicData*, AEIO_OutSpecH) { return A_Err_NONE; }

A_Err StartAdding(AEIO_BasicData* bd, AEIO_OutSpecH outH, A_long /*flags*/) try {
    AEGP_SuiteHandler s(bd->pica_basicP);
    if (!core().ok()) {
        report(s, core().error);
        return AEIO_Err_INITIALIZE_FAILED;
    }
    Options o = spec_options(s, outH);
    const std::string sj = scene_json(o);
    SceneInfo si = inspect(sj);
    if (!si.valid || si.errors) {
        report(s, si.valid ? "the scene has a problem: " + si.firstError
                           : sj.empty() ? "no scene is chosen. Choose one in the output module's Format Options."
                                        : "the scene can't be read: " + si.firstError);
        return AEIO_Err_INITIALIZE_FAILED;
    }

    auto job = std::make_shared<Job>();
    rk_scene* sc = nullptr;
    if (core().api.rk_scene_load_json(core().ctx, sj.c_str(), &sc) != RK_OK) {
        report(s, core().api.rk_context_last_error(core().ctx));
        return AEIO_Err_INITIALIZE_FAILED;
    }
    job->scene.reset(sc);

    // AE names the file with its own extension; the scene decides the real one.
    const std::string ae_path = out_path(s, outH);
    if (ae_path.empty()) return AEIO_Err_BAD_FILENAME;
    job->path = with_extension(ae_path, si.extension);
    if (job->path != ae_path) {
        // AE may have reserved its name with an empty file: don't leave it behind.
        std::error_code ec;
        std::filesystem::path reserved(widen(ae_path));
        if (std::filesystem::exists(reserved, ec) && std::filesystem::file_size(reserved, ec) == 0)
            std::filesystem::remove(reserved, ec);
    }

    A_long w = 0, h = 0;
    A_Fixed fps = 0;
    A_Time dur{};
    A_Ratio hsf{1, 1};
    A_FpLong rate = 0;
    AEIO_SndEncoding enc{};
    AEIO_SndSampleSize ss{};
    AEIO_SndChannels chans{};
    s.IOOutSuite()->AEGP_GetOutSpecDimensions(outH, &w, &h);
    s.IOOutSuite()->AEGP_GetOutSpecFPS(outH, &fps);
    s.IOOutSuite()->AEGP_GetOutSpecDuration(outH, &dur);
    s.IOOutSuite()->AEGP_GetOutSpecHSF(outH, &hsf);
    s.IOOutSuite()->AEGP_GetOutSpecSoundRate(outH, &rate);
    s.IOOutSuite()->AEGP_GetOutSpecSoundEncoding(outH, &enc);
    s.IOOutSuite()->AEGP_GetOutSpecSoundSampleSize(outH, &ss);
    s.IOOutSuite()->AEGP_GetOutSpecSoundChannels(outH, &chans);

    ExportSpec spec;
    spec.path = job->path;
    spec.video = si.video_used();
    spec.width = (int)w;
    spec.height = (int)h;
    spec.par_num = hsf.num > 0 ? (int)hsf.num : 1;
    spec.par_den = hsf.den > 0 ? (int)hsf.den : 1;
    spec.fps = fps_from_fixed((int32_t)fps);
    spec.total_frames = frames_in(dur.value, dur.scale, spec.fps);
    spec.hdr = si.hdr();
    spec.depth = spec.hdr != "none" ? Depth::F32 : si.deep() ? Depth::U16 : Depth::U8;
    spec.alpha = si.alpha();
    spec.audio = si.audio_used();
    spec.audio_from_host = rate > 0;  // the output module's Audio Output is on
    spec.sample_rate = rate > 0 ? (int)std::lround(rate) : 48000;
    spec.channels = chans == AEIO_SndChannels_MONO ? 1 : 2;
    job->sample_rate = spec.sample_rate;
    job->sample_format = ss == AEIO_SS_1   ? SampleFormat::U8
                         : ss == AEIO_SS_2 ? SampleFormat::S16
                         : enc == AEIO_E_SIGNED_FLOAT ? SampleFormat::F32
                                                      : SampleFormat::S32;
    if (spec.video && (spec.width <= 0 || spec.height <= 0 || spec.fps.num <= 0)) {
        report(s, "After Effects gave no frame size or frame rate for this render.");
        return AEIO_Err_INITIALIZE_FAILED;
    }

    if (job->ex.begin(core_fns(), core().ctx, job->scene.get(), spec) != RK_OK) {
        report(s, job->ex.error());
        return AEIO_Err_INITIALIZE_FAILED;
    }
    core().log(RK_LOG_INFO, "After Effects render to " + job->path + " with scene " + (si.name.empty() ? o.scene_id : si.name));
    std::lock_guard lk(g_jobs_mu);
    g_jobs[outH] = job;
    return A_Err_NONE;
} catch (...) {
    return callback_error();
}

A_Err AddFrame(AEIO_BasicData* bd, AEIO_OutSpecH outH, A_long frame_index, A_long frames, auto wP, auto /*origin0*/,
               A_Boolean /*was_compressed*/, auto /*inter0*/) try {
    AEGP_SuiteHandler s(bd->pica_basicP);
    auto job = job_for(outH);
    if (!job || !wP) return AEIO_Err_INAPPROPRIATE_ACTION;
    PF_PixelFormat pf = PF_PixelFormat_ARGB32;
    s.PFWorldSuite()->PF_GetPixelFormat(const_cast<PF_EffectWorld*>(wP), &pf);
    const Depth d = pf == PF_PixelFormat_ARGB128 ? Depth::F32 : pf == PF_PixelFormat_ARGB64 ? Depth::U16 : Depth::U8;
    AEIO_AlphaLabel label{};
    s.IOOutSuite()->AEGP_GetOutSpecAlphaLabel(outH, &label);
    const AlphaMode mode = label.alpha == AEIO_Alpha_STRAIGHT ? AlphaMode::Straight : AlphaMode::Premultiplied;
    if (!job->have_first_frame) {
        job->first_frame = frame_index;
        job->have_first_frame = true;
    }
    rk_result r = job->ex.add_frame(frame_index - job->first_frame, frames, wP->data, wP->rowbytes, (int)wP->width,
                                    (int)wP->height, d, mode);
    if (r != RK_OK) {
        if (!job->reported) report(s, job->ex.error());
        job->reported = true;
        return r == RK_E_IO ? AEIO_Err_DISK_FULL : AEIO_Err_INAPPROPRIATE_ACTION;
    }
    return A_Err_NONE;
} catch (...) {
    return callback_error();
}

A_Err AddSoundChunk(AEIO_BasicData* bd, AEIO_OutSpecH outH, auto start, A_u_long num_samples, auto data) try {
    AEGP_SuiteHandler s(bd->pica_basicP);
    auto job = job_for(outH);
    if (!job) return AEIO_Err_INAPPROPRIATE_ACTION;
    const int64_t at = start ? sample_at(start->value, start->scale, job->sample_rate) : 0;
    rk_result r = job->ex.add_audio(at, data, job->sample_format, num_samples);
    if (r != RK_OK) {
        if (!job->reported) report(s, job->ex.error());
        job->reported = true;
        return AEIO_Err_INAPPROPRIATE_ACTION;
    }
    return A_Err_NONE;
} catch (...) {
    return callback_error();
}

A_Err EndAdding(AEIO_BasicData* bd, AEIO_OutSpecH outH, A_long /*flags*/) try {
    AEGP_SuiteHandler s(bd->pica_basicP);
    std::shared_ptr<Job> job;
    {
        std::lock_guard lk(g_jobs_mu);
        auto it = g_jobs.find(outH);
        if (it == g_jobs.end()) return A_Err_NONE;
        job = it->second;
        g_jobs.erase(it);
    }
    // A stopped render ends here too: like AE's own formats, the frames so far are kept.
    rk_result r = job->ex.finish();
    if (r != RK_OK) {
        // After a failed frame or sound chunk the error was shown already, once is enough.
        if (!job->reported) report(s, job->ex.error());
        return AEIO_Err_INAPPROPRIATE_ACTION;
    }
    core().log(RK_LOG_INFO, "After Effects render finished: " + std::to_string(job->ex.frames_sent()) + " frame(s) to " +
                                job->path);
    return A_Err_NONE;
} catch (...) {
    return callback_error();
}

A_Err GetDepths(AEIO_BasicData*, AEIO_OutSpecH, AEIO_SupportedDepthFlags* which) {
    *which = AEIO_SupportedDepthFlags_DEPTH_24 | AEIO_SupportedDepthFlags_DEPTH_32 | AEIO_SupportedDepthFlags_DEPTH_48 |
             AEIO_SupportedDepthFlags_DEPTH_64 | AEIO_SupportedDepthFlags_DEPTH_96 | AEIO_SupportedDepthFlags_DEPTH_128;
    return A_Err_NONE;
}

A_Err UserAudioOptionsDialog(AEIO_BasicData*, AEIO_OutSpecH, A_Boolean* user_interacted) {
    *user_interacted = FALSE;  // the scene decides how sound is encoded
    return A_Err_NONE;
}

A_Err VerifyFileImportable(AEIO_BasicData*, AEIO_ModuleSignature, auto /*path*/, A_Boolean* importable) {
    *importable = FALSE;  // an output module only
    return A_Err_NONE;
}

// AE asks the module for these; the defaults (or nothing) are right for a movie writer.
constexpr auto use_default = [](auto...) -> A_Err { return AEIO_Err_USE_DFLT_CALLBACK; };
constexpr auto nothing = [](auto...) -> A_Err { return A_Err_NONE; };

}  // namespace

extern "C" __declspec(dllexport) A_Err EntryPointFunc(struct SPBasicSuite* pica_basicP, A_long /*major*/, A_long /*minor*/,
                                          AEGP_PluginID plugin_id, AEGP_GlobalRefcon* /*global_refcon*/) try {
    g_plugin_id = plugin_id;
    AEGP_SuiteHandler s(pica_basicP);

    AEIO_ModuleInfo info;
    std::memset(&info, 0, sizeof info);
    info.sig = 'RFLK';
    info.max_width = 2147483647;
    info.max_height = 2147483647;
    info.num_filetypes = 1;
    info.num_extensions = 1;
    info.num_clips = 0;
    info.create_kind.type = 'RFLK';
    info.create_kind.creator = 'RFLK';
    // AE shows a three-letter extension; the scene's own replaces it when the file is written.
    info.create_ext.pad = '.';
    info.create_ext.extension[0] = 'm';
    info.create_ext.extension[1] = 'p';
    info.create_ext.extension[2] = '4';
    copy_str(info.name, sizeof info.name, "Reflekt");
    info.num_aux_extensionsS = 0;
    info.flags = AEIO_MFlag_OUTPUT | AEIO_MFlag_FILE | AEIO_MFlag_VIDEO | AEIO_MFlag_AUDIO | AEIO_MFlag_HSF_AWARE |
                 AEIO_MFlag_CAN_DRAW_DEEP;
    info.flags2 = AEIO_MFlag2_CAN_DRAW_FLOAT | AEIO_MFlag2_CAN_DO_AUDIO_32;
    info.read_kinds[0].mac.type = 'RFLK';  // nothing to import: Reflekt reads no files into AE
    info.read_kinds[0].mac.creator = AEIO_ANY_CREATOR;

    AEIO_FunctionBlock4 f;
    std::memset(&f, 0, sizeof f);
    // Import (not offered).
    f.AEIO_InitInSpecFromFile = use_default;
    f.AEIO_InitInSpecInteractive = use_default;
    f.AEIO_DisposeInSpec = nothing;
    f.AEIO_FlattenOptions = use_default;
    f.AEIO_InflateOptions = use_default;
    f.AEIO_SynchInSpec = use_default;
    f.AEIO_GetActiveExtent = use_default;
    f.AEIO_GetInSpecInfo = use_default;
    f.AEIO_DrawSparseFrame = use_default;
    f.AEIO_GetDimensions = use_default;
    f.AEIO_GetDuration = use_default;
    f.AEIO_GetTime = use_default;
    f.AEIO_GetSound = use_default;
    f.AEIO_InqNextFrameTime = use_default;
    f.AEIO_SeqOptionsDlg = use_default;
    f.AEIO_GetNumAuxChannels = use_default;
    f.AEIO_GetAuxChannelDesc = use_default;
    f.AEIO_DrawAuxChannel = use_default;
    f.AEIO_FreeAuxChannel = use_default;
    f.AEIO_NumAuxFiles = use_default;
    f.AEIO_GetNthAuxFileSpec = use_default;
    f.AEIO_CloseSourceFiles = nothing;
    f.AEIO_CountUserData = nothing;
    f.AEIO_GetUserData = nothing;
    f.AEIO_VerifyFileImportable = VerifyFileImportable;
    // Output.
    f.AEIO_InitOutputSpec = InitOutputSpec;
    f.AEIO_GetFlatOutputOptions = GetFlatOutputOptions;
    f.AEIO_DisposeOutputOptions = DisposeOutputOptions;
    f.AEIO_UserOptionsDialog = UserOptionsDialog;
    f.AEIO_GetOutputInfo = GetOutputInfo;
    f.AEIO_OutputInfoChanged = OutputInfoChanged;
    f.AEIO_SetOutputFile = use_default;
    f.AEIO_StartAdding = StartAdding;
    f.AEIO_AddFrame = AddFrame;
    f.AEIO_EndAdding = EndAdding;
    f.AEIO_OutputFrame = nothing;  // stills only
    f.AEIO_WriteLabels = use_default;
    f.AEIO_GetSizes = use_default;
    f.AEIO_Flush = nothing;
    f.AEIO_AddSoundChunk = AddSoundChunk;
    f.AEIO_Idle = nothing;
    f.AEIO_GetDepths = GetDepths;
    f.AEIO_GetOutputSuffix = use_default;
    f.AEIO_SetUserData = nothing;
    f.AEIO_AddMarker = nothing;  // chapters from comp markers: a later step
    f.AEIO_UserAudioOptionsDialog = UserAudioOptionsDialog;
    // AEIO_AddMarker3 and AEIO_GetMimeType stay null from the memset (no AEIO_MFlag2_CAN_DO_MARKERS_3,
    // no XMP). Not named here: the members after UserAudioOptionsDialog differ between SDK
    // versions, and naming one an SDK lacks stops the build.

    A_Err err = s.RegisterSuite()->AEGP_RegisterIO(plugin_id, 0, &info, &f);
    // When AE quits, end any render AE never sent EndAdding for, while reflekt_core.dll is
    // still loaded: it closes the encoder and removes the unfinished file.
    if (!err)
        s.RegisterSuite()->AEGP_RegisterDeathHook(plugin_id, [](auto, auto) -> A_Err {
            std::map<AEIO_OutSpecH, std::shared_ptr<Job>> left;
            {
                std::lock_guard lk(g_jobs_mu);
                left.swap(g_jobs);
            }
            return A_Err_NONE;  // `left` goes here: each Export cancels and removes its partial file
        }, nullptr);
    return err;
} catch (...) {
    return callback_error();
}
