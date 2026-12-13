/*
 * reflekt.h — stable C ABI of reflekt_core (DRAFT, M0).
 *
 * Rules that keep this ABI stable across hosts and compilers:
 *  - Only opaque handles, fixed-width integers, doubles and UTF-8 strings cross the boundary.
 *  - Every struct starts with `uint32_t struct_size`; the core reads only the fields that fit,
 *    so new fields can be appended without breaking old hosts.
 *  - No exceptions, no C++ types, no ownership transfer of host memory: frames are copied or
 *    referenced only for the duration of the call unless RK_FRAME_KEEP_REFERENCE is set.
 *  - Strings returned by the core are owned by the core and valid until the next call on the
 *    same handle (or until rk_*_destroy), unless stated otherwise.
 */
#ifndef REFLEKT_H
#define REFLEKT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(REFLEKT_CORE_STATIC)
#  define RK_API
#  define RK_CALL
#elif defined(_WIN32)
#  if defined(REFLEKT_CORE_BUILD)
#    define RK_API __declspec(dllexport)
#  else
#    define RK_API __declspec(dllimport)
#  endif
#  define RK_CALL __cdecl
#else
#  define RK_API __attribute__((visibility("default")))
#  define RK_CALL
#endif

#define RK_ABI_VERSION 1u

/* ---------- results ---------- */
typedef enum rk_result {
    RK_OK = 0,
    RK_E_INVALID_ARG = -1,
    RK_E_SCENE_INVALID = -2,     /* validation errors; see rk_export_last_error */
    RK_E_FFMPEG_MISSING = -3,    /* FFmpeg DLLs not found or wrong major version */
    RK_E_ENCODER_UNAVAILABLE = -4,
    RK_E_IO = -5,
    RK_E_CANCELLED = -6,
    RK_E_OUT_OF_MEMORY = -7,
    RK_E_UNSUPPORTED = -8,       /* e.g. a media file with no decodable stream */
    RK_E_INTERNAL = -100
} rk_result;

/* ---------- opaque handles ---------- */
typedef struct rk_context rk_context; /* one per process/host; owns FFmpeg load, probe cache, logger */
typedef struct rk_scene   rk_scene;   /* parsed + migrated + validated scene */
typedef struct rk_export  rk_export;  /* one running export */
typedef struct rk_stream_info rk_stream_info;
typedef struct rk_audio_info  rk_audio_info;

/* ---------- logging ---------- */
typedef enum rk_log_level { RK_LOG_ERROR = 0, RK_LOG_WARN, RK_LOG_INFO, RK_LOG_DEBUG, RK_LOG_TRACE } rk_log_level;
typedef enum rk_phase {
    RK_PHASE_PRE_INIT = 0, RK_PHASE_INIT, RK_PHASE_PRE_OPEN, RK_PHASE_OPEN,
    RK_PHASE_ENCODE, RK_PHASE_PRE_CLOSE, RK_PHASE_CLOSE
} rk_phase;
typedef void (RK_CALL *rk_log_fn)(void* user, rk_log_level level, rk_phase phase, const char* utf8_message);

/* ---------- context ---------- */
typedef struct rk_context_desc {
    uint32_t struct_size;
    uint32_t abi_version;           /* = RK_ABI_VERSION */
    const char* host_name;          /* "Premiere Pro 26.3.2", "Reflekt Transcode", ... */
    const char* ffmpeg_dir;         /* NULL = bundled; else user-chosen folder (GPL build) */
    const char* store_dir;          /* NULL = %LOCALAPPDATA%\Reflekt */
    rk_log_fn log_fn;               /* optional */
    void* log_user;
    rk_log_level log_level;         /* messages above this level are dropped (default INFO) */
    int32_t log_to_file;            /* 1 = write <store>/logs/<host>-<timestamp>.log */
    int32_t log_retention_days;     /* delete our own log files older than this; 0 = keep */
} rk_context_desc;

RK_API rk_result   RK_CALL rk_context_create(const rk_context_desc* desc, rk_context** out);
RK_API void        RK_CALL rk_context_destroy(rk_context* ctx);
/* JSON: FFmpeg versions + licence + configuration, OS, GPUs, driver. */
RK_API const char* RK_CALL rk_context_system_info_json(rk_context* ctx);
/* JSON: encoders/filters/muxers with AVOption tables and live HW probe results
   (e.g. {"av1_nvenc": {"compiled": true, "usable": false, "reason": "..."}}). */
RK_API const char* RK_CALL rk_context_capabilities_json(rk_context* ctx, int force_reprobe);

/* ---------- preset store ---------- */
/* JSON array of {"id","name","revision","modifiedAt","path"} for every scene in the store. */
RK_API const char* RK_CALL rk_store_list_json(rk_context* ctx);
/* Atomically writes a scene. expected_revision > 0 enables optimistic concurrency: the save fails
   with RK_E_IO if the stored revision differs. The saved revision is returned in *out_revision. */
RK_API rk_result   RK_CALL rk_store_save_scene_json(rk_context* ctx, const char* utf8_json,
                                                    int64_t expected_revision, int64_t* out_revision);
RK_API const char* RK_CALL rk_store_dir(rk_context* ctx);
/* Offers the built-in scenes in library_dir (UTF-8 path) to the store once each; returns how many were added
   (negative on error, see rk_context_last_error). Never overwrites, never re-adds a scene the user deleted. */
RK_API int32_t     RK_CALL rk_store_sync_library(rk_context* ctx, const char* library_dir);
/* Post-process commands only run when approved on this PC (exact command + working folder, UTF-8).
   Editors approve what the user types and ask before approving a command that came in a scene. */
RK_API int32_t     RK_CALL rk_store_is_command_trusted(rk_context* ctx, const char* command, const char* working_dir);
RK_API rk_result   RK_CALL rk_store_set_command_trusted(rk_context* ctx, const char* command, const char* working_dir, int32_t trusted);
/* Where a scene sends output is approved the same way: kind "network" (an output URL), "file" (an output
   file name pattern that leaves the folder the host exports to) or "attachment" (an MKV attachment path);
   value exactly as in the scene (UTF-8, before tokens expand). Validation reports unapproved ones
   (E_OUTPUT_UNAPPROVED, W_ATTACHMENT_UNAPPROVED). is_destination_trusted is 1 for values that need no
   approval; approving one of those records nothing. */
RK_API int32_t     RK_CALL rk_store_is_destination_trusted(rk_context* ctx, const char* kind, const char* value);
RK_API rk_result   RK_CALL rk_store_set_destination_trusted(rk_context* ctx, const char* kind, const char* value, int32_t trusted);
RK_API const char* RK_CALL rk_context_last_error(rk_context* ctx);
/* Lets host plug-ins write into the same log (file + callback) as the core. */
RK_API void        RK_CALL rk_context_log(rk_context* ctx, rk_log_level level, const char* utf8_message);

/* ---------- scenes ---------- */
/* On RK_E_SCENE_INVALID (unparseable / structurally broken) the reason is in rk_context_last_error. */
RK_API rk_result   RK_CALL rk_scene_load_json(rk_context* ctx, const char* utf8_json, rk_scene** out);
RK_API rk_result   RK_CALL rk_scene_load_from_store(rk_context* ctx, const char* scene_id, rk_scene** out);
RK_API void        RK_CALL rk_scene_destroy(rk_scene* scene);
/* Migrated JSON at current schemaVersion. */
RK_API const char* RK_CALL rk_scene_to_json(rk_scene* scene);
/* Validation findings: [{"severity":"error|warning|info","nodeId":"...","code":"...","message":"...","overridable":true}]
   A hardware encoder that can't run on this PC and has a stand-in (the same codec on another GPU vendor
   or the processor) gives an info finding {"code":"I_ENCODER_FALLBACK","replacement":"hevc_amf",...}
   instead of an error; rk_scene_summary, rk_scene_host_hints_json and the export use the stand-in. */
RK_API const char* RK_CALL rk_scene_validate_json(rk_scene* scene, const rk_stream_info* host_video,
                                                  const rk_audio_info* host_audio);
/* One-line human summary for the host UI, e.g. "HEVC NVENC · CQ 19 · MP4 · 10-bit · AAC 320k". */
RK_API const char* RK_CALL rk_scene_summary(rk_scene* scene);
/* File extension (without dot) the primary file output will use, e.g. "mp4". */
RK_API const char* RK_CALL rk_scene_primary_extension(rk_scene* scene);
/* What the scene needs from the host, so every host renders the same way:
   {"video":{"used":true,"hdr":"none|pq|hlg","deepColor":false,"alpha":false},
    "audio":{"used":true,"tracks":[-1]}, "extension":"mp4"}
   deepColor = some active video encoder writes more than 8 bits (render in 32-bit float). */
RK_API const char* RK_CALL rk_scene_host_hints_json(rk_scene* scene);

/* ---------- media description ---------- */
typedef enum rk_pixel_format {
    RK_PIX_BGRA8 = 0,          /* 8-bit BGRA, top-down */
    RK_PIX_BGRA16,             /* 16-bit BGRA (Premiere 0..32768 scale handled by core) */
    RK_PIX_BGRA32F,
    RK_PIX_VUYA8,              /* Premiere VUYA 4:4:4:4 */
    RK_PIX_VUYA32F,            /* Premiere VUYA 4:4:4:4 float, Rec.709 (Y 0..1, U/V -0.5..0.5) */
    RK_PIX_YUV420P8,           /* planar 4:2:0 */
    RK_PIX_YUV420P10,
    RK_PIX_P010
} rk_pixel_format;

typedef enum rk_field_order { RK_FIELD_PROGRESSIVE = 0, RK_FIELD_TFF, RK_FIELD_BFF } rk_field_order;

struct rk_stream_info {
    uint32_t struct_size;
    int32_t width, height;
    int32_t par_num, par_den;
    int32_t fps_num, fps_den;
    int32_t timebase_num, timebase_den;
    rk_field_order field_order;
    rk_pixel_format pixel_format;
    /* FFmpeg enum values (AVColorRange, AVColorSpace, AVColorPrimaries, AVColorTransferCharacteristic);
       0 = unspecified -> scene/defaults decide. */
    int32_t color_range, color_space, color_primaries, color_transfer;
    int32_t has_alpha;
    int64_t total_frames;      /* -1 if unknown (streaming) */
};

struct rk_audio_info {
    uint32_t struct_size;
    int32_t sample_rate;
    int32_t channels;
    const char* channel_layout; /* FFmpeg layout string: "stereo", "5.1", "5.1(side)" */
    int32_t planar_float;       /* 1 = float planar (Premiere native) */
    int32_t track_index;        /* host track feeding this stream; -1 = master mix */
};

typedef struct rk_chapter {
    uint32_t struct_size;
    int64_t start_us, end_us;
    const char* title;          /* UTF-8 */
} rk_chapter;

/* ---------- export ---------- */
typedef struct rk_export_desc {
    uint32_t struct_size;
    rk_scene* scene;
    const char* host_output_path;     /* Premiere's chosen path; resolves {host_path} */
    const rk_stream_info* video;      /* NULL = no video */
    const rk_audio_info* audio;       /* array of audio inputs */
    uint32_t audio_count;
    const rk_chapter* chapters;
    uint32_t chapter_count;
    uint32_t flags;                   /* RK_EXPORT_* */
} rk_export_desc;

#define RK_EXPORT_NULL_OUTPUT   0x1u  /* Scene Test: encode but discard */
#define RK_FRAME_KEEP_REFERENCE 0x1u  /* host guarantees buffer lifetime until release callback */
/* The planes already hold the core's own layout for the stream's pixel format: VUYA32F as
 * 16-bit Y, U, V, A planes exactly as the core converts them (include/reflekt/vuya32f.h), the
 * planar YUV formats unchanged; strides positive. Only for VUYA32F, YUV420P8, YUV420P10 and P010.
 * With RK_FRAME_KEEP_REFERENCE the core reads the planes in place, without a copy, and calls
 * release once it no longer needs them (possibly later, on another thread). reflekt-encoder.exe
 * uses this for frames in its shared memory. */
#define RK_FRAME_SHARED_LAYOUT  0x2u

typedef struct rk_video_frame {
    uint32_t struct_size;
    int64_t pts;                      /* in rk_stream_info.timebase */
    const uint8_t* planes[4];
    int32_t strides[4];               /* bytes; negative = bottom-up */
    uint32_t flags;
    void (RK_CALL *release)(void* user, const struct rk_video_frame* frame); /* with KEEP_REFERENCE */
    void* release_user;
} rk_video_frame;

typedef struct rk_progress {
    uint32_t struct_size;
    int64_t frames_encoded;
    double encode_fps;
    int64_t bytes_written;
    rk_phase phase;
} rk_progress;

/* On failure *out may still receive a handle so the host can read rk_export_last_error;
   always call rk_export_destroy on a non-NULL handle. */
RK_API rk_result   RK_CALL rk_export_begin(rk_context* ctx, const rk_export_desc* desc, rk_export** out);
/* Blocks only when the internal bounded queue is full (back-pressure). Thread-safe per input. */
RK_API rk_result   RK_CALL rk_export_push_video(rk_export* ex, const rk_video_frame* frame);
/* `planes` = channel pointers for planar float, or one interleaved pointer. */
RK_API rk_result   RK_CALL rk_export_push_audio(rk_export* ex, uint32_t audio_index, const float* const* planes,
                                                int32_t sample_count);
/* Flush encoders, write trailers, run post-processing. */
RK_API rk_result   RK_CALL rk_export_finish(rk_export* ex);
/* Safe from any thread; returns immediately. Subsequent pushes return RK_E_CANCELLED. */
RK_API void        RK_CALL rk_export_cancel(rk_export* ex);
RK_API void        RK_CALL rk_export_get_progress(rk_export* ex, rk_progress* out);
RK_API const char* RK_CALL rk_export_last_error(rk_export* ex);
RK_API const char* RK_CALL rk_export_filtergraph_description(rk_export* ex);
/* Deletes partial outputs if the export did not finish successfully. */
RK_API void        RK_CALL rk_export_destroy(rk_export* ex);

/* ---------- media files (Reflekt Transcode) ---------- */
/* Describes a media file (UTF-8 path), or NULL (see rk_context_last_error):
   {"path","format","durationSec","video":{"codec","width","height","fps","pixelFormat","bitDepth","fieldOrder",
    "colorRange","colorSpace","colorPrimaries","colorTransfer","hasAlpha","frames"}|null,
    "audio":[{"index","codec","channels","layout","sampleRate","language","title"}],"chapters":[{"startSec","endSec","title"}]} */
RK_API const char* RK_CALL rk_media_probe_json(rk_context* ctx, const char* utf8_path);

typedef struct rk_transcode rk_transcode;
typedef enum rk_transcode_state {
    RK_TRANSCODE_RUNNING = 0, RK_TRANSCODE_DONE, RK_TRANSCODE_FAILED, RK_TRANSCODE_CANCELLED
} rk_transcode_state;
typedef struct rk_transcode_desc {
    uint32_t struct_size;
    rk_scene* scene;                  /* copied; may be destroyed after start */
    const char* input_path;           /* UTF-8 */
    const char* output_path;          /* UTF-8; resolves {host_path} in the scene's file outputs */
    uint32_t flags;                   /* RK_EXPORT_*, RK_TRANSCODE_* */
} rk_transcode_desc;
/* Decode the video on the GPU (NVDEC, else D3D11VA) when it can take the stream: H.264,
   HEVC, AV1 or VP9 in 4:2:0, 8 or 10 bit. Frames are downloaded for the scene's filters.
   _HEVC: only HEVC sources, which the GPU decoded as fast or faster than a 14-core processor
   with a fraction of its time; H.264 decoded faster on the processor. The environment
   variable REFLEKT_HWDEC=1/0 overrides both. */
#define RK_TRANSCODE_HW_DECODE       0x100u
#define RK_TRANSCODE_HW_DECODE_HEVC  0x200u
typedef struct rk_transcode_status {
    uint32_t struct_size;
    rk_transcode_state state;
    double fraction;                  /* 0..1 by source time */
    int64_t frames_encoded;
    double encode_fps;
    int64_t bytes_written;
    /* Added in 0.2: a size limit with x264/x265 runs two passes (the first writes nothing);
       pass is 1 or 2 of passes == 2, else 1 of 1. Filled only when struct_size covers them. */
    int32_t pass;
    int32_t passes;
    int32_t gpu_decode;               /* 1 when the video is decoded on the GPU */
} rk_transcode_status;
/* Runs on its own thread; the source is read, decoded and pushed through the same
   export path as a host plug-in, file-input chapters become chapters. */
RK_API rk_result   RK_CALL rk_transcode_start(rk_context* ctx, const rk_transcode_desc* desc, rk_transcode** out);
RK_API void        RK_CALL rk_transcode_get_status(rk_transcode* t, rk_transcode_status* out);
RK_API void        RK_CALL rk_transcode_cancel(rk_transcode* t);
RK_API rk_result   RK_CALL rk_transcode_wait(rk_transcode* t);  /* blocks until it ends */
RK_API const char* RK_CALL rk_transcode_last_error(rk_transcode* t);
RK_API void        RK_CALL rk_transcode_destroy(rk_transcode* t);  /* cancels and waits if still running */

#ifdef __cplusplus
}
#endif
#endif /* REFLEKT_H */
