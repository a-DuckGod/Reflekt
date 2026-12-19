// C ABI facade. Every entry point catches exceptions: nothing C++ crosses the boundary.
#include "context.h"
#include "export.h"
#include "fallback.h"
#include "postprocess.h"
#include "store.h"
#include "transcode.h"
#include "trust.h"

#include <reflekt/product_config.h>

#define RK_GUARD(expr_on_exception) \
    catch (const std::bad_alloc&) { expr_on_exception; } catch (...) { expr_on_exception; }

namespace {
const char* keep(std::string& slot, std::string value) {
    slot = std::move(value);
    return slot.c_str();
}
bool ready(rk_context* ctx) { return ctx && ctx->ffmpeg.loaded; }
}  // namespace

extern "C" {

RK_API rk_result RK_CALL rk_context_create(const rk_context_desc* desc, rk_context** out) {
    if (!out) return RK_E_INVALID_ARG;
    *out = nullptr;
    if (!desc || desc->struct_size < offsetof(rk_context_desc, log_level) || desc->abi_version != RK_ABI_VERSION) return RK_E_INVALID_ARG;
    try {
        auto* ctx = new rk_context();
        *out = ctx;
        ctx->host_name = desc->host_name ? desc->host_name : "unknown host";
        rk_log_level lvl = desc->struct_size >= offsetof(rk_context_desc, log_level) + sizeof(rk_log_level) ? desc->log_level : RK_LOG_INFO;
        ctx->log.configure(lvl, desc->log_fn, desc->log_user);
        ctx->store_dir = desc->store_dir && *desc->store_dir ? std::filesystem::path(rk::widen(desc->store_dir)) : rk::default_store_dir();
        if (desc->struct_size >= sizeof(rk_context_desc) && desc->log_to_file) {
            std::string prefix;
            for (char c : ctx->host_name) prefix += (isalnum((unsigned char)c) ? c : '_');
            ctx->log.open_file(ctx->store_dir / "logs", prefix, desc->log_retention_days);
        }
        rk::PhaseScope ps(RK_PHASE_INIT);
        std::string err = rk::load_ffmpeg(desc->ffmpeg_dir ? desc->ffmpeg_dir : "", ctx->ffmpeg);
        if (!err.empty()) {
            ctx->returned().last_error = err;
            ctx->log.log(RK_LOG_ERROR, "{}", err);
            return RK_E_FFMPEG_MISSING;
        }
        ctx->log.install_ffmpeg_hook();
        ctx->log.log(RK_LOG_INFO, "{} {} core ready for {}; FFmpeg {} ({}) from {}", REFLEKT_PRODUCT_NAME, REFLEKT_VERSION,
                     ctx->host_name, ctx->ffmpeg.version, ctx->ffmpeg.license, ctx->ffmpeg.dir);
        return RK_OK;
    }
    RK_GUARD(return RK_E_INTERNAL)
}

RK_API void RK_CALL rk_context_destroy(rk_context* ctx) { delete ctx; }

RK_API const char* RK_CALL rk_context_last_error(rk_context* ctx) {
    if (!ctx) return "";
    return ctx->returned().last_error.c_str();
}

RK_API void RK_CALL rk_context_log(rk_context* ctx, rk_log_level level, const char* msg) {
    if (!ctx || !msg) return;
    try { ctx->log.write(level, rk::Logger::current_phase(), std::string("[host] ") + msg); }
    RK_GUARD(return)
}

RK_API const char* RK_CALL rk_context_system_info_json(rk_context* ctx) {
    if (!ready(ctx)) return "{}";
    try {
        auto s = rk::system_info_json(ctx);
        return keep(ctx->returned().scratch, std::move(s));
    }
    RK_GUARD(return "{}")
}

RK_API const char* RK_CALL rk_context_capabilities_json(rk_context* ctx, int force_reprobe) {
    if (!ready(ctx)) return "{}";
    try {
        auto s = rk::capabilities_json(ctx, force_reprobe != 0);
        return keep(ctx->returned().scratch, std::move(s));
    }
    RK_GUARD(return "{}")
}

// ---- store ----
RK_API const char* RK_CALL rk_store_list_json(rk_context* ctx) {
    if (!ctx) return "[]";
    try {
        auto s = rk::list_scenes_json(ctx->store_dir);
        return keep(ctx->returned().scratch, std::move(s));
    }
    RK_GUARD(return "[]")
}

RK_API rk_result RK_CALL rk_store_save_scene_json(rk_context* ctx, const char* json, int64_t expected_revision, int64_t* out_revision) {
    if (!ctx || !json) return RK_E_INVALID_ARG;
    try {
        long long rev = 0;
        std::string err;
        if (!rk::save_scene(ctx->store_dir, json, expected_revision, rev, err)) {
            ctx->returned().last_error = err;
            return RK_E_IO;
        }
        if (out_revision) *out_revision = rev;
        return RK_OK;
    }
    RK_GUARD(return RK_E_INTERNAL)
}

RK_API int32_t RK_CALL rk_store_is_command_trusted(rk_context* ctx, const char* command, const char* working_dir) {
    if (!ctx || !command) return 0;
    try {
        return rk::is_command_trusted(ctx->store_dir, command, working_dir ? working_dir : "") ? 1 : 0;
    }
    RK_GUARD(return 0)
}

RK_API rk_result RK_CALL rk_store_set_command_trusted(rk_context* ctx, const char* command, const char* working_dir, int32_t trusted) {
    if (!ctx || !command) return RK_E_INVALID_ARG;
    try {
        std::string err;
        if (!rk::set_command_trusted(ctx->store_dir, command, working_dir ? working_dir : "", trusted != 0, err)) {
            ctx->returned().last_error = err;
            return RK_E_IO;
        }
        return RK_OK;
    }
    RK_GUARD(return RK_E_INTERNAL)
}

RK_API int32_t RK_CALL rk_store_is_destination_trusted(rk_context* ctx, const char* kind, const char* value) {
    if (!ctx || !kind || !value) return 0;
    try {
        return rk::is_destination_kind(kind) && rk::is_destination_trusted(ctx->store_dir, kind, value) ? 1 : 0;
    }
    RK_GUARD(return 0)
}

RK_API rk_result RK_CALL rk_store_set_destination_trusted(rk_context* ctx, const char* kind, const char* value, int32_t trusted) {
    if (!ctx || !kind || !value) return RK_E_INVALID_ARG;
    try {
        std::string err;
        if (!rk::set_destination_trusted(ctx->store_dir, kind, value, trusted != 0, err)) {
            ctx->returned().last_error = err;
            return rk::is_destination_kind(kind) ? RK_E_IO : RK_E_INVALID_ARG;
        }
        return RK_OK;
    }
    RK_GUARD(return RK_E_INTERNAL)
}

RK_API int32_t RK_CALL rk_store_sync_library(rk_context* ctx, const char* library_dir) {
    if (!ctx || !library_dir) return -1;
    try {
        std::string err;
        int n = rk::sync_library(ctx->store_dir, rk::widen(library_dir), err);
        if (!err.empty()) {
            ctx->returned().last_error = err;
        }
        return n;
    }
    RK_GUARD(return -1)
}

RK_API const char* RK_CALL rk_store_dir(rk_context* ctx) {
    if (!ctx) return "";
    return keep(ctx->returned().scratch, rk::narrow(ctx->store_dir.wstring()));
}

// ---- scenes ----
RK_API rk_result RK_CALL rk_scene_load_json(rk_context* ctx, const char* json, rk_scene** out) {
    if (!ctx || !json || !out) return RK_E_INVALID_ARG;
    *out = nullptr;
    try {
        std::string err;
        auto s = rk::parse_scene(json, err);
        if (!s) {
            ctx->returned().last_error = err;
            return RK_E_SCENE_INVALID;
        }
        auto* h = new rk_scene();
        h->ctx = ctx;
        h->scene = std::move(*s);
        *out = h;
        return RK_OK;
    }
    RK_GUARD(return RK_E_INTERNAL)
}

RK_API rk_result RK_CALL rk_scene_load_from_store(rk_context* ctx, const char* scene_id, rk_scene** out) {
    if (!ctx || !scene_id || !out) return RK_E_INVALID_ARG;
    *out = nullptr;
    try {
        // The id becomes a file name: ..\..\x must not read files outside the store.
        if (!rk::is_scene_id(scene_id)) {
            ctx->returned().last_error = std::string("not a scene id (a lowercase UUID): ") + scene_id;
            return RK_E_INVALID_ARG;
        }
        auto txt = rk::read_text_file(rk::scene_path(ctx->store_dir, scene_id));
        if (!txt) {
            ctx->returned().last_error = std::string("scene ") + scene_id + " not found in " + rk::narrow(ctx->store_dir.wstring());
            return RK_E_IO;
        }
        return rk_scene_load_json(ctx, txt->c_str(), out);
    }
    RK_GUARD(return RK_E_INTERNAL)
}

RK_API void RK_CALL rk_scene_destroy(rk_scene* s) { delete s; }

RK_API const char* RK_CALL rk_scene_to_json(rk_scene* s) {
    if (!s) return "";
    try { return keep(s->json_out, s->scene.doc.dump(2)); }
    RK_GUARD(return "")
}

RK_API const char* RK_CALL rk_scene_validate_json(rk_scene* s, const rk_stream_info* v, const rk_audio_info* a) {
    if (!s || !ready(s->ctx)) return "[]";
    try { return keep(s->findings_out, rk::findings_to_json(rk::validate_scene(s->ctx, s->scene, v, a)).dump()); }
    RK_GUARD(return "[]")
}

RK_API const char* RK_CALL rk_scene_summary(rk_scene* s) {
    if (!s) return "";
    try {
        if (!ready(s->ctx)) return keep(s->summary_out, rk::scene_summary(s->scene));
        // Describes what will actually run here: a swapped hardware encoder shows as
        // "hevc_amf (instead of hevc_nvenc)".
        rk::Scene eff = s->scene;
        const auto subs = rk::apply_encoder_fallbacks(s->ctx, eff);
        return keep(s->summary_out, rk::scene_summary(eff, &subs));
    }
    RK_GUARD(return "")
}

RK_API const char* RK_CALL rk_scene_primary_extension(rk_scene* s) {
    if (!s || !ready(s->ctx)) return "";
    try { return keep(s->ext_out, rk::scene_primary_extension(s->scene)); }
    RK_GUARD(return "")
}

RK_API const char* RK_CALL rk_scene_host_hints_json(rk_scene* s) {
    if (!s || !ready(s->ctx)) return "{}";
    try {
        rk::Scene eff = s->scene;  // the frames the encoder that runs here wants
        rk::apply_encoder_fallbacks(s->ctx, eff);
        return keep(s->hints_out, rk::scene_host_hints(eff));
    }
    RK_GUARD(return "{}")
}

// ---- export ----
RK_API rk_result RK_CALL rk_export_begin(rk_context* ctx, const rk_export_desc* d, rk_export** out) {
    if (!ready(ctx)) return RK_E_FFMPEG_MISSING;
    if (!out) return RK_E_INVALID_ARG;
    *out = nullptr;
    if (!d || d->struct_size < sizeof(rk_export_desc)) return RK_E_INVALID_ARG;
    try { return rk::export_begin(ctx, d, out); }
    RK_GUARD(return RK_E_INTERNAL)
}

RK_API rk_result RK_CALL rk_export_push_video(rk_export* ex, const rk_video_frame* f) {
    if (!ex || !f || f->struct_size < sizeof(rk_video_frame)) return RK_E_INVALID_ARG;
    try { return rk::export_push_video(ex, f); }
    RK_GUARD(return RK_E_INTERNAL)
}

RK_API rk_result RK_CALL rk_export_push_audio(rk_export* ex, uint32_t idx, const float* const* planes, int32_t n) {
    if (!ex) return RK_E_INVALID_ARG;
    try { return rk::export_push_audio(ex, idx, planes, n); }
    RK_GUARD(return RK_E_INTERNAL)
}

RK_API rk_result RK_CALL rk_export_finish(rk_export* ex) {
    if (!ex) return RK_E_INVALID_ARG;
    try { return rk::export_finish(ex); }
    RK_GUARD(return RK_E_INTERNAL)
}

RK_API void RK_CALL rk_export_cancel(rk_export* ex) {
    if (ex) rk::export_cancel(ex);
}

RK_API void RK_CALL rk_export_get_progress(rk_export* ex, rk_progress* p) {
    if (!ex || !p) return;
    try {
        rk_progress current{sizeof current};
        rk::export_progress(ex, &current);
        const auto size = p->struct_size;
        if (size >= offsetof(rk_progress, frames_encoded) + sizeof(p->frames_encoded)) p->frames_encoded = current.frames_encoded;
        if (size >= offsetof(rk_progress, encode_fps) + sizeof(p->encode_fps)) p->encode_fps = current.encode_fps;
        if (size >= offsetof(rk_progress, bytes_written) + sizeof(p->bytes_written)) p->bytes_written = current.bytes_written;
        if (size >= offsetof(rk_progress, phase) + sizeof(p->phase)) p->phase = current.phase;
    }
    RK_GUARD(return)
}

RK_API const char* RK_CALL rk_export_last_error(rk_export* ex) {
    if (!ex) return "";
    std::lock_guard lk(ex->err_mu);
    ex->error_out = ex->error;
    return ex->error_out.c_str();
}

RK_API const char* RK_CALL rk_export_filtergraph_description(rk_export* ex) {
    if (!ex) return "";
    std::string s;
    for (auto& c : ex->chains) s += c->graph_desc + "\n";
    ex->graph_out = s;
    return ex->graph_out.c_str();
}

RK_API void RK_CALL rk_export_destroy(rk_export* ex) {
    try { rk::export_destroy(ex); }
    RK_GUARD(return)
}

// ---- media files / Transcode ----
RK_API const char* RK_CALL rk_media_probe_json(rk_context* ctx, const char* path) {
    if (!ready(ctx) || !path) return nullptr;
    try {
        std::string err;
        std::string j = rk::media_probe_json(path, err);
        if (j.empty()) {
            ctx->returned().last_error = err;
            return nullptr;
        }
        return keep(ctx->returned().scratch, std::move(j));
    }
    RK_GUARD(return nullptr)
}

RK_API rk_result RK_CALL rk_transcode_start(rk_context* ctx, const rk_transcode_desc* d, rk_transcode** out) {
    if (!ready(ctx)) return RK_E_FFMPEG_MISSING;
    if (!out) return RK_E_INVALID_ARG;
    *out = nullptr;
    if (!d || d->struct_size < sizeof(rk_transcode_desc)) return RK_E_INVALID_ARG;
    try { return rk::transcode_start(ctx, d, out); }
    RK_GUARD(return RK_E_INTERNAL)
}

RK_API void RK_CALL rk_transcode_get_status(rk_transcode* t, rk_transcode_status* s) {
    if (!t || !s) return;
    const auto size = s->struct_size;
    if (size >= offsetof(rk_transcode_status, state) + sizeof(s->state)) s->state = (rk_transcode_state)t->state.load();
    if (size >= offsetof(rk_transcode_status, fraction) + sizeof(s->fraction)) s->fraction = t->fraction;
    if (size >= offsetof(rk_transcode_status, frames_encoded) + sizeof(s->frames_encoded)) s->frames_encoded = t->frames;
    if (size >= offsetof(rk_transcode_status, encode_fps) + sizeof(s->encode_fps)) s->encode_fps = t->fps;
    if (size >= offsetof(rk_transcode_status, bytes_written) + sizeof(s->bytes_written)) s->bytes_written = t->bytes;
    if (size >= offsetof(rk_transcode_status, pass) + sizeof(s->pass)) s->pass = t->pass;
    if (size >= offsetof(rk_transcode_status, passes) + sizeof(s->passes)) s->passes = t->passes;
    if (size >= offsetof(rk_transcode_status, gpu_decode) + sizeof(s->gpu_decode)) s->gpu_decode = t->gpu_decode;
}

RK_API void RK_CALL rk_transcode_cancel(rk_transcode* t) {
    if (!t) return;
    t->cancel = true;
    std::lock_guard lk(t->mu);
    if (t->active_export) rk::export_cancel(t->active_export);
}

RK_API rk_result RK_CALL rk_transcode_wait(rk_transcode* t) {
    if (!t) return RK_E_INVALID_ARG;
    if (t->worker.joinable()) t->worker.join();
    std::lock_guard lk(t->mu);
    return t->result;
}

RK_API const char* RK_CALL rk_transcode_last_error(rk_transcode* t) {
    if (!t) return "";
    std::lock_guard lk(t->mu);
    t->error_out = t->error;
    return t->error_out.c_str();
}

RK_API void RK_CALL rk_transcode_destroy(rk_transcode* t) {
    if (!t) return;
    rk_transcode_cancel(t);
    if (t->worker.joinable()) t->worker.join();
    delete t;
}

}  // extern "C"
