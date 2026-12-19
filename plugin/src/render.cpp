// The export: Premiere/AME renders frames and audio, the core encodes them.
//
// Video comes either from the push loop (Exporter Utility Suite: Premiere drives
// rendering in parallel and calls us per finished frame - fastest) or, for HDR
// scenes, from the colour-managed pull renderer (Sequence Render Suite), the only
// API that takes the export colour space. If the push loop is refused, we fall
// back to pull. Audio is pulled in step with the video so both streams advance
// together. Markers become chapters. Scenes that want host audio tracks get the sequence's
// Multichannel master split into tracks (see audio_tracks.h).
#include "render.h"

#include "audio_tracks.h"
#include "params.h"
#include "remote.h"

#include <reflekt/product_config.h>

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <numeric>
#include <vector>

namespace rfx {

namespace {

struct ExportJob {
    Instance& in;
    exDoExportRec2* rec;
    bool has_lut = false;
    Core& c;
    rk_export* ex = nullptr;

    // video
    bool video = false;
    rk_stream_info vi{};
    PrPixelFormat pixfmt = PrPixelFormat_BGRA_4444_8u;
    PrTime ticks_per_frame = 0, ticks_per_second = 0;
    int64_t total_frames = 0, frames_sent = 0;
    bool bottom_up = true;

    // audio
    bool audio = false;
    csSDK_uint32 audio_id = 0;
    bool audio_open = false;
    int channels = 2;  // channels asked of Premiere: the export setting, or every master channel when split
    double sample_rate = 48000;
    int64_t total_samples = 0, samples_sent = 0;
    csSDK_int32 max_blip = 4096;
    std::vector<std::vector<float>> abuf;
    // Multi-track: the master's channels go to several audio inputs (audio_tracks.h).
    audio_tracks::Plan tracks;
    int host_master = 0;  // channels in the sequence's audio master, as Premiere reported them
    std::vector<std::vector<float>> mixbuf;  // the split master summed to stereo, for a "mix" input

    std::string error;
    std::atomic<bool> aborted{false};

    // Audio thread (push mode): Premiere's audio render is latency-bound (~32 ms per quarter
    // second with the CPU idle; 7.7 s for an audio-only minute), so fetched inside the serial
    // push loop it added ~2.3 s to a 1080p60 minute. On its own thread it overlaps the video.
    // A failure there doesn't fail the export: the rest of the audio is fetched serially
    // after the video, from a rewound position. REFLEKT_PR_SERIAL_AUDIO=1 turns it off.
    std::thread audio_thread;
    std::atomic<std::thread::id> audio_tid{};  // set by the audio thread itself, read by fail()
    std::mutex error_mu;
    std::string audio_error;  // fail() called on the audio thread lands here
    bool want_audio_thread = false;
    double audio_thread_ms = 0;
    // The audio thread stays about a second ahead of the video and no more. Left alone it
    // finishes the whole timeline's audio while the video is still near the start, and the
    // muxer, which holds back at most 10 s of one stream waiting for the other, then writes
    // audio far from its video (measured: up to 46 s apart in a 60 s file), which players
    // reading from a slow disk or the network have to seek back and forth for.
    std::atomic<int64_t> video_frames{0};  // frames_sent, for the audio thread
    std::atomic<bool> video_done{false};
    std::mutex pace_mu;
    std::condition_variable pace_cv;
    double paced_ms = 0;  // time the audio thread spent waiting for the video

    // Where the time goes in the push loop, logged at the end of the export: time inside
    // our callback (video push, audio pull) vs time Premiere spends between callbacks.
    struct Timing {
        using clock = std::chrono::steady_clock;
        double video_ms = 0, audio_ms = 0, callback_ms = 0, between_ms = 0, max_callback_ms = 0;
        int64_t callbacks = 0;
        clock::time_point last_return{};
        std::atomic<int> inside{0};
        int max_inside = 0;
        std::vector<DWORD> threads;
        double callback_cpu_ms = 0;  // CPU time of the calling thread inside the callbacks
        static double ms(clock::time_point a, clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); }
        static double filetime_ms(FILETIME f) { return (double)(((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime) / 1e4; }
        static double thread_cpu_ms() {
            FILETIME c, e, k, u;
            return GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u) ? filetime_ms(k) + filetime_ms(u) : 0;
        }
        static double process_cpu_ms() {
            FILETIME c, e, k, u;
            return GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u) ? filetime_ms(k) + filetime_ms(u) : 0;
        }
    } timing;

    explicit ExportJob(Instance& i, exDoExportRec2* r, bool lut) : in(i), rec(r), has_lut(lut), c(core()) {}

    // ---- the export itself: inside the host, or in reflekt-encoder.exe ----
    // REFLEKT_PR_OUT_OF_PROCESS=1 runs it in a process of its own, so a crash in FFmpeg, an
    // encoder library or a GPU driver ends that process and fails the export, not the host.
    // It costs one more copy of each frame (into shared memory). If the process can't be
    // started the export runs inside the host as usual.
    std::unique_ptr<RemoteExport> remote;
    std::string scene_json;
    rk_result begin(const rk_export_desc& d) {
        // The encoder process carries one audio stream; a multi-track export stays in the host.
        if (RemoteExport::wanted() && d.audio_count > 1)
            log(RK_LOG_WARN, "the encoder process takes one audio track, this export has " + std::to_string(d.audio_count) +
                                 "; encoding inside the host");
        else if (RemoteExport::wanted()) {
            remote = std::make_unique<RemoteExport>(c);
            bool started = false;
            const rk_result r = remote->begin(scene_json, d, started);
            if (started) return r;
            log(RK_LOG_WARN, "the encoder process is not available (" + remote->last_error() + "); encoding inside the host");
            remote.reset();
        }
        return c.api.rk_export_begin(c.ctx, &d, &ex);
    }
    std::string begin_error() {
        if (remote) return remote->last_error();
        const char* e = ex ? c.api.rk_export_last_error(ex) : c.api.rk_context_last_error(c.ctx);
        return e ? std::string(e) : std::string();
    }
    rk_result push_video(const rk_video_frame& f) { return remote ? remote->push_video(f) : ex ? c.api.rk_export_push_video(ex, &f) : RK_E_INTERNAL; }
    rk_result push_audio(uint32_t index, const float* const* planes, int planes_count, int n) {
        return remote ? remote->push_audio(planes, planes_count, n) : ex ? c.api.rk_export_push_audio(ex, index, planes, n) : RK_E_INTERNAL;
    }
    std::string last_error() {
        if (remote) return remote->last_error();
        const char* e = ex ? c.api.rk_export_last_error(ex) : nullptr;
        return e ? std::string(e) : std::string();
    }
    void cancel() {
        if (remote) remote->cancel();
        else if (ex) c.api.rk_export_cancel(ex);
    }
    rk_result finish() {
        if (remote) return remote->finish();
        return ex ? c.api.rk_export_finish(ex) : RK_E_INTERNAL;
    }
    void destroy() {
        remote.reset();
        if (ex) c.api.rk_export_destroy(ex);
        ex = nullptr;
    }

    void log(rk_log_level l, const std::string& m) const { c.log(l, m); }

    bool fail(const std::string& m) {
        std::lock_guard lk(error_mu);
        std::string& target = std::this_thread::get_id() == audio_tid.load() ? audio_error : error;
        if (target.empty()) target = m;
        return false;
    }

    // 8-bit SDR asks for Rec.709 VUYA: Premiere hands over its own YUV, so nothing is
    // clipped to RGB gamut (saturated or super-white source values survive) and neither
    // side spends CPU on a YUV->RGB->YUV round trip.
    // When every output is 8-bit 4:2:0 (scene hint chroma420, progressive), ask for planar
    // 4:2:0 instead: Premiere produces less than half the data and the core only copies it.
    void set_depth(int bits, bool yuv = false, bool planar420 = false) {
        // 10-bit SDR, every output 4:2:0: Premiere's P010 (Y plane, then interleaved Cb/Cr),
        // 3 bytes per pixel instead of float VUYA's 16. Reading the frame is the limit there
        // (~3.5 GB/s in Premiere, rounds 9-10), so the size is what counts.
        if (bits == 16 && planar420) {
            pixfmt = PrPixelFormat_YUV_420_MPEG4_FRAME_PICTURE_BIPLANAR_10u_as16u_709;
            vi.pixel_format = RK_PIX_P010;
            return;
        }
        if (bits == 8 && planar420) {
            pixfmt = PrPixelFormat_YUV_420_MPEG2_FRAME_PICTURE_PLANAR_8u_709;
            vi.pixel_format = RK_PIX_YUV420P8;
            return;
        }
        if (bits == 8 && yuv) {
            pixfmt = PrPixelFormat_VUYA_4444_8u_709;
            vi.pixel_format = RK_PIX_VUYA8;
            return;
        }
        // 10-bit SDR: float VUYA, the same YUV-from-Premiere reasoning at higher precision.
        // (Premiere's 10-bit 4:2:0 formats are biplanar, and the SDK has no call that returns
        // their chroma plane.)
        if (bits == 16 && yuv) {
            pixfmt = PrPixelFormat_VUYA_4444_32f_709;
            vi.pixel_format = RK_PIX_VUYA32F;
            return;
        }
        pixfmt = bits == 32 ? PrPixelFormat_BGRA_4444_32f : bits == 16 ? PrPixelFormat_BGRA_4444_16u : PrPixelFormat_BGRA_4444_8u;
        vi.pixel_format = bits == 32 ? RK_PIX_BGRA32F : bits == 16 ? RK_PIX_BGRA16 : RK_PIX_BGRA8;
    }
    int depth() const { return pixfmt == PrPixelFormat_BGRA_4444_32f ? 32 : pixfmt == PrPixelFormat_BGRA_4444_16u ? 16 : 8; }
    bool yuv() const { return pixfmt == PrPixelFormat_VUYA_4444_8u_709; }
    bool yuv_float() const { return pixfmt == PrPixelFormat_VUYA_4444_32f_709; }
    bool planar() const { return pixfmt == PrPixelFormat_YUV_420_MPEG2_FRAME_PICTURE_PLANAR_8u_709; }
    bool p010() const { return pixfmt == PrPixelFormat_YUV_420_MPEG4_FRAME_PICTURE_BIPLANAR_10u_as16u_709; }
    const char* format_name() const { return planar() ? "YUV 4:2:0 planar 709" : p010() ? "P010 709" : yuv() ? "VUYA 709" : yuv_float() ? "VUYA float 709" : depth() == 32 ? "BGRA float" : depth() == 16 ? "BGRA 16" : "BGRA 8"; }
    bool format_refused = false;  // Premiere delivered another format than the one requested

    // ---- audio ----
    // Each GetAudio call costs Premiere ~1.7 ms however short it is (measured in AME: one
    // frame's worth per call was half of the push loop's time). So audio is fetched ahead in
    // chunks of up to a quarter second, with the largest blip Premiere allows for that span.
    csSDK_int32 small_blip = 4096;  // the blip for one video frame: the fallback size
    int64_t audio_calls = 0;
    bool pull_audio_until(int64_t target) {
        if (!audio_open) return true;
        target = std::min(target, total_samples);
        if (samples_sent >= target) return true;
        target = std::min(total_samples, std::max(target, samples_sent + (int64_t)max_blip));  // fetch a whole blip ahead
        while (samples_sent < target) {
            int n = (int)std::min<int64_t>(max_blip, target - samples_sent);
            std::vector<float*> ptrs;
            for (auto& ch : abuf) ptrs.push_back(ch.data());
            prSuiteError e = in.audio->GetAudio(audio_id, (csSDK_uint32)n, ptrs.data(), kPrFalse);
            ++audio_calls;
            if (e == exportReturn_Abort || e == suiteError_CompilerCompileAbort) {  // the user pressed Cancel
                aborted = true;
                return false;
            }
            if (e != malNoError && max_blip > small_blip && n > small_blip) {
                log(RK_LOG_WARN, "Premiere refused an audio blip of " + std::to_string(n) + " samples (error " + std::to_string(e) +
                                     "); using " + std::to_string(small_blip));
                max_blip = small_blip;
                if (!resync_audio()) return false;
                continue;
            }
            if (e != malNoError) return fail("Premiere could not render audio (error " + std::to_string(e) + ").");
            std::vector<const float*> cptrs(ptrs.begin(), ptrs.end());
            if (!push_audio_blip(cptrs.data(), n)) return false;
            samples_sent += n;
        }
        return true;
    }

    // One blip of Premiere's audio to the core: as it is, or split into the scene's tracks.
    bool push_audio_blip(const float* const* master, int n) {
        if (!tracks.split) {
            rk_result r = push_audio(0, master, channels, n);
            return r == RK_OK || fail(last_error());
        }
        for (size_t i = 0; i < tracks.inputs.size(); ++i) {
            const int track = tracks.inputs[i];
            const float* planes[2] = {};
            int count = audio_tracks::planes_of(track, master, channels, planes);
            if (track < 0) {
                float* out[2] = {};
                for (size_t ch = 0; ch < mixbuf.size(); ++ch) out[ch] = mixbuf[ch].data();
                audio_tracks::mix(master, channels, (size_t)n, out, (int)mixbuf.size());
                count = (int)mixbuf.size();
                for (int ch = 0; ch < count; ++ch) planes[ch] = out[ch];
            }
            rk_result r = push_audio((uint32_t)i, planes, count, n);
            if (r != RK_OK) return fail(last_error());
        }
        return true;
    }

    // Premiere's read position after a failed call is unknown: rewind and skip to where we
    // were, so audio cannot drift out of sync.
    bool resync_audio() {
        std::vector<float*> ptrs;
        for (auto& ch : abuf) ptrs.push_back(ch.data());
        if (in.audio->ResetAudioToBeginning(audio_id) != malNoError) return fail("Premiere could not rewind the audio.");
        for (int64_t skipped = 0; skipped < samples_sent;) {
            int k = (int)std::min<int64_t>(max_blip, samples_sent - skipped);
            if (in.audio->GetAudio(audio_id, (csSDK_uint32)k, ptrs.data(), kPrFalse) != malNoError)
                return fail("Premiere could not render audio while resyncing.");
            skipped += k;
        }
        return true;
    }

    // Called on the first accepted frame, so a refused pixel format (retried from scratch)
    // never has audio running alongside.
    void start_audio_thread() {
        if (!want_audio_thread || !audio_open || audio_thread.joinable() || samples_sent >= total_samples) return;
        audio_thread = std::thread([this] {
            audio_tid = std::this_thread::get_id();
            const auto t0 = Timing::clock::now();
            const int64_t lead = (int64_t)sample_rate;  // one second
            while (samples_sent < total_samples && !aborted && audio_error.empty()) {
                if (!video_done && samples_sent > samples_for_frames(video_frames) + lead) {
                    const auto w0 = Timing::clock::now();
                    std::unique_lock lk(pace_mu);
                    // The timeout covers a wake-up sent between the check above and the wait.
                    pace_cv.wait_for(lk, std::chrono::milliseconds(50));
                    paced_ms += Timing::ms(w0, Timing::clock::now());
                    continue;
                }
                if (!pull_audio_until(samples_sent + max_blip)) break;
            }
            audio_thread_ms = Timing::ms(t0, Timing::clock::now()) - paced_ms;
        });
    }

    // After the video: wait for the audio thread (cancel first when the export failed or was
    // cancelled, which releases a push waiting for queue room). If it failed, the main thread
    // finishes the audio serially from a rewound position.
    void join_audio_thread(bool stopping) {
        if (!audio_thread.joinable()) return;
        video_done = true;  // nothing left to keep pace with: fetch the rest
        pace_cv.notify_all();
        if (stopping) cancel();
        audio_thread.join();
        audio_thread = std::thread();
        audio_tid = std::thread::id{};
        if (!audio_error.empty() && !stopping && !aborted) {
            log(RK_LOG_WARN, "fetching audio alongside the video failed (" + audio_error + "); fetching the rest after the video");
            audio_error.clear();
            want_audio_thread = false;
            resync_audio();
        }
    }

    int64_t samples_for_frames(int64_t frames) const {
        return (int64_t)std::llround((double)frames * (double)ticks_per_frame * sample_rate / (double)ticks_per_second);
    }

    // ---- video ----
    bool push_ppix(PPixHand pix, int64_t frame_index, int repeat) {
        char* base = nullptr;
        csSDK_int32 row_bytes = 0;
        if (!planar() && !p010() && (in.ppix->GetPixels(pix, PrPPixBufferAccess_ReadOnly, &base) != malNoError || !base))
            return fail("Premiere returned an empty frame.");
        PrPixelFormat got = pixfmt;
        if (in.ppix->GetPixelFormat(pix, &got) == malNoError && got != pixfmt) {
            if (frames_sent == 0) format_refused = true;
            return fail("Premiere delivered pixel format " + std::to_string((unsigned)got) + " instead of the requested " +
                        std::to_string((unsigned)pixfmt) + ".");
        }
        in.ppix->GetRowBytes(pix, &row_bytes);
        prRect bounds{};
        in.ppix->GetBounds(pix, &bounds);
        int w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
        if (w != vi.width || h != vi.height)
            return fail("Frame size changed during export (" + std::to_string(w) + "x" + std::to_string(h) + ").");

        rk_video_frame f{};
        f.struct_size = sizeof f;
        if (planar() || p010()) {
            // The suite returns each plane's top-left row and its (possibly negative) row step.
            // For P010 it returns the luma plane and the interleaved Cb/Cr plane, and no third.
            char* p[3] = {};
            csSDK_uint32 rb[3] = {};
            const int planes = p010() ? 2 : 3;
            if (!in.ppix2 || in.ppix2->GetYUV420PlanarBuffers(pix, PrPPixBufferAccess_ReadOnly, &p[0], &rb[0], &p[1], &rb[1], &p[2], &rb[2]) != malNoError ||
                !p[0] || !p[1] || (planes == 3 && !p[2]) || std::abs((csSDK_int32)rb[0]) < w * (planes == 2 ? 2 : 1)) {
                if (frames_sent == 0) format_refused = true;
                return fail("Premiere did not return the planes of a 4:2:0 frame.");
            }
            for (int i = 0; i < planes; ++i) {
                f.planes[i] = reinterpret_cast<const uint8_t*>(p[i]);
                f.strides[i] = (int32_t)(csSDK_int32)rb[i];
            }
        } else if (bottom_up) {  // first row in memory is the bottom of the picture
            f.planes[0] = reinterpret_cast<const uint8_t*>(base) + (ptrdiff_t)(h - 1) * row_bytes;
            f.strides[0] = -row_bytes;
        } else {
            f.planes[0] = reinterpret_cast<const uint8_t*>(base);
            f.strides[0] = row_bytes;
        }
        auto t0 = Timing::clock::now();
        for (int i = 0; i < std::max(1, repeat); ++i) {
            f.pts = frame_index + i;
            rk_result r = push_video(f);
            if (r == RK_E_CANCELLED) {
                aborted = true;
                return false;
            }
            if (r != RK_OK) return fail(last_error());
            ++frames_sent;
        }
        video_frames = frames_sent;
        pace_cv.notify_one();
        auto t1 = Timing::clock::now();
        if (want_audio_thread) start_audio_thread();
        bool ok = audio_thread.joinable() || pull_audio_until(samples_for_frames(frames_sent));
        if (ok && aborted) ok = false;  // Cancel seen by the audio thread
        timing.video_ms += Timing::ms(t0, t1);
        timing.audio_ms += Timing::ms(t1, Timing::clock::now());
        return ok;
    }

    std::string timing_summary() const {
        const Timing& t = timing;
        if (t.callbacks == 0) return {};
        const double n = (double)t.callbacks;
        char buf[480];
        snprintf(buf, sizeof buf,
                 "push loop timing: %lld callbacks on %zu thread(s), at most %d at once; per callback %.2f ms inside "
                 "(video push %.2f, audio pull %.2f, max %.1f), %.2f ms in Premiere between callbacks; %lld audio calls",
                 (long long)t.callbacks, t.threads.size(), t.max_inside, t.callback_ms / n, t.video_ms / n, t.audio_ms / n,
                 t.max_callback_ms, t.callbacks > 1 ? t.between_ms / (n - 1) : 0.0, (long long)audio_calls);
        std::string out = buf;
        if (audio_thread_ms > 0)
            out += ", fetched on the audio thread in " + std::to_string(audio_thread_ms / 1000).substr(0, 5) + " s (plus " +
                   std::to_string(paced_ms / 1000).substr(0, 5) + " s waiting for the video)";
        return out;
    }
};

prSuiteError push_callback(csSDK_uint32 /*pass*/, csSDK_uint32 frame, csSDK_uint32 repeat, PPixHand pix, void* data) {
    auto* job = static_cast<ExportJob*>(data);
    auto& t = job->timing;
    auto enter = ExportJob::Timing::clock::now();
    const double cpu_enter = ExportJob::Timing::thread_cpu_ms();
    int now_inside = ++t.inside;
    t.max_inside = std::max(t.max_inside, now_inside);
    if (t.callbacks > 0) t.between_ms += ExportJob::Timing::ms(t.last_return, enter);
    DWORD tid = GetCurrentThreadId();
    if (std::find(t.threads.begin(), t.threads.end(), tid) == t.threads.end()) t.threads.push_back(tid);

    prSuiteError result = malNoError;
    if (!job->push_ppix(pix, frame, (int)repeat)) result = job->aborted ? exportReturn_Abort : exportReturn_InternalError;
    else if (repeat > 1 && job->in.util) job->in.util->ReportIntermediateProgressForRepeatedVideoFrame(job->rec->exporterPluginID, repeat - 1);

    t.callback_cpu_ms += ExportJob::Timing::thread_cpu_ms() - cpu_enter;
    t.last_return = ExportJob::Timing::clock::now();
    double inside_ms = ExportJob::Timing::ms(enter, t.last_return);
    t.callback_ms += inside_ms;
    t.max_callback_ms = std::max(t.max_callback_ms, inside_ms);
    ++t.callbacks;
    --t.inside;
    return result;
}

// Converts Premiere ticks-per-frame into an exact rational frame rate.
void frame_rate(PrTime tps, PrTime tpf, int32_t& num, int32_t& den) {
    PrTime g = std::gcd(tps, tpf);
    PrTime n = tps / g, d = tpf / g;
    while (n > INT32_MAX || d > INT32_MAX) { n /= 10; d /= 10; }
    num = (int32_t)n;
    den = (int32_t)d;
}

std::vector<std::pair<rk_chapter, std::string>> read_markers(Instance& in, exDoExportRec2* rec, PrTime tps) {
    std::vector<std::pair<rk_chapter, std::string>> out;
    if (!in.markers || !rec->timelineData) return out;
    csSDK_uint32 count = 0;
    if (in.markers->GetMarkerCount(rec->timelineData, &count) != malNoError) return out;
    for (csSDK_uint32 i = 0; i < count; ++i) {
        PrTime start = 0, dur = 0;
        in.markers->GetMarkerStartTime(rec->timelineData, i, &start);
        in.markers->GetMarkerDuration(rec->timelineData, i, &dur);
        if (start < rec->startTime || start >= rec->endTime) continue;
        std::string name;
        size_t size = 0;
        if (in.memory && in.markers->GetMarkerNameSize(rec->timelineData, i, &size) == malNoError && size > 0) {
            PrMemoryPtr buf = in.memory->NewPtrClear((csSDK_uint32)(size + sizeof(prUTF16Char)));
            if (buf && in.markers->GetMarkerName(rec->timelineData, i, &buf) == malNoError)
                name = from_u16(reinterpret_cast<const prUTF16Char*>(buf));
            if (buf) in.memory->PrDisposePtr(buf);
        }
        rk_chapter ch{};
        ch.struct_size = sizeof ch;
        ch.start_us = (int64_t)((double)(start - rec->startTime) * 1e6 / (double)tps);
        ch.end_us = dur > 0 ? (int64_t)((double)(start + dur - rec->startTime) * 1e6 / (double)tps) : 0;
        out.push_back({ch, name.empty() ? "Chapter " + std::to_string(out.size() + 1) : name});
    }
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.first.start_us < b.first.start_us; });
    // Chapters without a duration run until the next one (or the end).
    int64_t end_us = (int64_t)((double)(rec->endTime - rec->startTime) * 1e6 / (double)tps);
    // A marker whose duration runs past the export ends with it, so players don't show a
    // chapter longer than the file.
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i].first.end_us <= out[i].first.start_us)
            out[i].first.end_us = i + 1 < out.size() ? out[i + 1].first.start_us : end_us;
        out[i].first.end_us = std::min(out[i].first.end_us, end_us);
    }
    return out;
}

std::string output_path(Instance& in, csSDK_uint32 file_object) {
    if (!in.file) return {};
    csSDK_int32 len = 0;
    in.file->GetPlatformPath(file_object, &len, nullptr);
    if (len <= 0) return {};
    std::vector<prUTF16Char> buf((size_t)len + 1, 0);
    in.file->GetPlatformPath(file_object, &len, buf.data());
    return from_u16(buf.data());
}

bool param_int(Instance& in, csSDK_uint32 exID, const char* id, csSDK_int32& out) {
    exParamValues v{};
    v.structVersion = 1;
    if (in.params->GetParamValue(exID, 0, id, &v) != malNoError) return false;
    out = v.value.intValue;
    return true;
}

}  // namespace

prMALError do_export(Instance& in, exDoExportRec2* rec, bool has_lut) {
    const csSDK_uint32 exID = rec->exporterPluginID;
    Core& c = core();
    if (!c.ok()) {
        in.report(exID, PrSDKErrorSuite3::kEventTypeError, REFLEKT_PRODUCT_NAME, c.error);
        return exportReturn_ErrLastErrorSet;
    }
    auto t0 = std::chrono::steady_clock::now();
    const double process_cpu0 = ExportJob::Timing::process_cpu_ms();
    ExportJob job(in, rec, has_lut);

    if (!in.params || !in.time) {
        in.report(exID, PrSDKErrorSuite3::kEventTypeError, REFLEKT_PRODUCT_NAME, "Premiere did not provide the required exporter suites.");
        return exportReturn_ErrLastErrorSet;
    }

    // ---- scene ----
    std::string scene_json = effective_scene_json(in, exID);
    job.scene_json = scene_json;
    SceneInfo si = inspect(scene_json);
    if (!si.valid || si.errors) {
        in.report(exID, PrSDKErrorSuite3::kEventTypeError, REFLEKT_PRODUCT_NAME, si.valid ? si.firstError : "No valid scene selected.");
        return exportReturn_ErrLastErrorSet;
    }
    for (auto& s : scenes())
        if (s.id == si.id && s.revision > si.revision)
            c.log(RK_LOG_INFO, "using the scene saved with these export settings (rev " + std::to_string(si.revision) +
                                   "); the library has rev " + std::to_string(s.revision));
    rk_scene* scene = nullptr;
    if (c.api.rk_scene_load_json(c.ctx, scene_json.c_str(), &scene) != RK_OK || !scene) {
        std::string err = c.api.rk_context_last_error(c.ctx);
        in.report(exID, PrSDKErrorSuite3::kEventTypeError, REFLEKT_PRODUCT_NAME, err.empty() ? "The scene could not be loaded." : err);
        return exportReturn_ErrLastErrorSet;
    }

    in.time->GetTicksPerSecond(&job.ticks_per_second);
    if (job.ticks_per_second <= 0) {  // durations and sample counts below divide by it
        c.api.rk_scene_destroy(scene);
        in.report(exID, PrSDKErrorSuite3::kEventTypeError, REFLEKT_PRODUCT_NAME, "Premiere gave no time base for this export.");
        return exportReturn_ErrLastErrorSet;
    }
    const PrTime duration = rec->endTime - rec->startTime;

    // ---- video settings (Premiere's standard params) ----
    job.video = rec->exportVideo && si.hints["video"].value("used", true);
    std::string hdr = si.hints["video"].value("hdr", "none");
    // Frame depth: 8-bit unless the scene writes >8 bits. SDR deep colour uses 16-bit (half
    // the bandwidth of float, still above 10-bit precision); HDR uses 32-bit float.
    // ("Use Maximum Render Quality" is about scaling quality, not depth.)
    bool deep = si.hints["video"].value("deepColor", false);
    if (job.video) {
        exParamValues w{}, h{}, fps{}, par{}, field{};
        for (auto* v : {&w, &h, &fps, &par, &field}) v->structVersion = 1;
        in.params->GetParamValue(exID, 0, ADBEVideoWidth, &w);
        in.params->GetParamValue(exID, 0, ADBEVideoHeight, &h);
        in.params->GetParamValue(exID, 0, ADBEVideoFPS, &fps);
        in.params->GetParamValue(exID, 0, ADBEVideoAspect, &par);
        in.params->GetParamValue(exID, 0, ADBEVideoFieldType, &field);
        job.ticks_per_frame = fps.value.timeValue;
        if (job.ticks_per_frame <= 0) {  // every frame count below divides by it
            c.api.rk_scene_destroy(scene);
            in.report(exID, PrSDKErrorSuite3::kEventTypeError, REFLEKT_PRODUCT_NAME, "Premiere gave no frame rate for this export. Check the Video settings.");
            return exportReturn_ErrLastErrorSet;
        }
        auto& vi = job.vi;
        vi.struct_size = sizeof vi;
        vi.width = w.value.intValue;
        vi.height = h.value.intValue;
        if (vi.width <= 0 || vi.height <= 0) {
            c.api.rk_scene_destroy(scene);
            in.report(exID, PrSDKErrorSuite3::kEventTypeError, REFLEKT_PRODUCT_NAME, "Premiere gave no frame size for this export. Check the Video settings.");
            return exportReturn_ErrLastErrorSet;
        }
        vi.par_num = par.value.ratioValue.numerator > 0 ? par.value.ratioValue.numerator : 1;
        vi.par_den = par.value.ratioValue.denominator > 0 ? par.value.ratioValue.denominator : 1;
        frame_rate(job.ticks_per_second, job.ticks_per_frame, vi.fps_num, vi.fps_den);
        vi.timebase_num = vi.fps_den;
        vi.timebase_den = vi.fps_num;
        vi.field_order = field.value.intValue == prFieldsUpperFirst ? RK_FIELD_TFF : field.value.intValue == prFieldsLowerFirst ? RK_FIELD_BFF : RK_FIELD_PROGRESSIVE;
        // REFLEKT_PR_RGB=1 forces the previous BGRA path (for comparisons).
        wchar_t rgb_env[4];
        const bool force_rgb = GetEnvironmentVariableW(L"REFLEKT_PR_RGB", rgb_env, 4) > 0 && rgb_env[0] == L'1';
        // REFLEKT_PR_VUYA=1 skips planar 4:2:0 and asks for VUYA (for comparisons).
        const bool force_vuya = GetEnvironmentVariableW(L"REFLEKT_PR_VUYA", rgb_env, 4) > 0 && rgb_env[0] == L'1';
        const bool planar420 = hdr == "none" && !force_rgb && !force_vuya &&
                               si.hints["video"].value(deep ? "chroma420deep" : "chroma420", false) && vi.field_order == RK_FIELD_PROGRESSIVE;
        // HDR frames are 16-bit BGRA: half the data of float (reading the frame is what limits
        // a 4K HDR export), and 15 bits per channel are more than the 10 or 12 the file keeps;
        // PQ and HLG signals stay within 0..1, so nothing lies above the 16-bit range. Compared
        // in Media Encoder 2027's colour-managed renderer (December 2026, 1080p PQ clip to
        // 12-bit 4:4:4 FFV1): every sample within one code value of the float export (2 % of
        // luma samples off by one), the PQ peak unclipped, and the export at 65.5 fps instead
        // of 44.3. REFLEKT_PR_HDR16=0 asks for float frames as before; if the host refuses
        // 16-bit, the export starts over with float frames.
        wchar_t hdr16_env[4];
        const bool hdr_float = GetEnvironmentVariableW(L"REFLEKT_PR_HDR16", hdr16_env, 4) > 0 && hdr16_env[0] == L'0';
        const bool hdr16 = hdr != "none" && !hdr_float;
        job.set_depth(!deep ? 8 : hdr == "none" || hdr16 ? 16 : 32, hdr == "none" && !force_rgb, planar420);
        // Colour of the RGB frames we asked Premiere for (see query_color_space).
        vi.color_space = hdr == "none" ? 1 : 9;       // bt709 / bt2020nc: matrix the core converts with
        vi.color_primaries = hdr == "none" ? 1 : 9;   // bt709 / bt2020
        vi.color_transfer = hdr == "pq" ? 16 : hdr == "hlg" ? 18 : 1;
        vi.has_alpha = si.hints["video"].value("alpha", false) ? 1 : 0;
        job.total_frames = duration / job.ticks_per_frame;
        vi.total_frames = job.total_frames;
        wchar_t env[8];
        if (GetEnvironmentVariableW(L"REFLEKT_PR_TOPDOWN", env, 8) > 0) job.bottom_up = env[0] != L'1';
    }

    // ---- audio settings ----
    job.audio = rec->exportAudio && si.hints["audio"].value("used", true) && in.audio;
    std::vector<rk_audio_info> ainfos;
    const char* layout = "stereo";
    std::string audio_desc = "off";
    csSDK_int32 master_type = 0;  // the sequence's audio master (PrAudioChannelType), when split
    if (job.audio) {
        // Host tracks the scene wants: -1 = the mix, n >= 0 = host track n (a master channel pair).
        std::vector<int> wanted;
        if (si.hints["audio"].contains("tracks") && si.hints["audio"]["tracks"].is_array())
            for (auto& t : si.hints["audio"]["tracks"])
                if (t.is_number_integer()) wanted.push_back(t.get<int>());
        int master = 0;
        if (in.info) {
            PrParam p{};
            if (in.info->GetExportSourceInfo(exID, kExportInfo_NumAudioChannels, &p) == malNoError) master = p.mInt32;
            p = PrParam{};
            if (in.info->GetExportSourceInfo(exID, kExportInfo_AudioChannelsType, &p) == malNoError) master_type = p.mInt32;
        }
        if (master <= 0)  // Premiere didn't say: the master's type tells mono / stereo / 5.1
            master = master_type == kPrAudioChannelType_Mono ? 1 : master_type == kPrAudioChannelType_Stereo ? 2 : master_type == kPrAudioChannelType_51 ? 6 : 0;
        wchar_t master_env[8];  // REFLEKT_PR_MASTER_CHANNELS=N: ask for N master channels (for tests)
        if (GetEnvironmentVariableW(L"REFLEKT_PR_MASTER_CHANNELS", master_env, 8) > 0) master = _wtoi(master_env);
        job.tracks = audio_tracks::plan(wanted, master);
        job.host_master = master;
    }
    if (job.audio && job.tracks.split && job.tracks.inputs.empty()) {
        c.log(RK_LOG_WARN, "audio: " + audio_tracks::describe(job.tracks) + "; the scene's audio inputs get nothing");
        job.audio = false;
    }
    if (job.audio) {
        exParamValues rate{};
        rate.structVersion = 1;
        in.params->GetParamValue(exID, 0, ADBEAudioRatePerSecond, &rate);
        csSDK_int32 ch_type = kPrAudioChannelType_Stereo;
        param_int(in, exID, ADBEAudioNumChannels, ch_type);
        // Premiere 26 stores the standard ADBEAudioRatePerSecond as an int param (48000), while
        // the SDK sample registers it as float; read whichever member holds a sane rate.
        double r = rate.value.floatValue;
        if (!(r >= 1000.0 && r <= 768000.0)) r = rate.value.intValue;
        job.sample_rate = r >= 1000.0 && r <= 768000.0 ? r : 48000.0;
        // Premiere 26 stores a channel count here (1 / 2 / 6), not the PrAudioChannelType enum (5.1 == 3).
        job.channels = ch_type == kPrAudioChannelType_Mono ? 1 : (ch_type == kPrAudioChannelType_51 || ch_type == 6) ? 6 : 2;
        layout = job.channels == 1 ? "mono" : job.channels == 6 ? "5.1" : "stereo";
        audio_desc = layout;
        // A mix-only scene from a Multichannel master: Premiere's stereo is master channels 1-2
        // alone, so fold every channel into the mix here (muted tracks arrive silent).
        if (!job.tracks.split && audio_tracks::should_fold(master_type == kPrAudioChannelType_MaxChannel, job.host_master, job.channels))
            job.tracks = audio_tracks::fold(job.host_master, job.channels);
        if (!job.tracks.split) {
            rk_audio_info ai{};
            ai.struct_size = sizeof ai;
            ai.sample_rate = (int32_t)job.sample_rate;
            ai.channels = job.channels;
            ai.channel_layout = layout;
            ai.planar_float = 1;
            ai.track_index = -1;  // Premiere hands us the sequence mix
            ainfos.push_back(ai);
        } else {
            // Every master channel, whatever the export settings' Channels say; each input gets
            // its pair (or the summed mix).
            job.channels = job.tracks.master_channels;
            audio_desc = audio_tracks::describe(job.tracks);
            for (int track : job.tracks.inputs) {
                rk_audio_info ai{};
                ai.struct_size = sizeof ai;
                ai.sample_rate = (int32_t)job.sample_rate;
                ai.channels = track < 0 ? audio_tracks::mix_channels_of(job.tracks) : audio_tracks::channels_of(track, job.channels);
                ai.channel_layout = audio_tracks::layout_of(ai.channels);
                ai.planar_float = 1;
                ai.track_index = track;
                ainfos.push_back(ai);
            }
            const int mix_channels = audio_tracks::mix_channels_of(job.tracks);
            if (std::find(job.tracks.inputs.begin(), job.tracks.inputs.end(), -1) != job.tracks.inputs.end())
                job.mixbuf.assign((size_t)mix_channels, {});
            c.log(RK_LOG_INFO, "audio: " + audio_desc +
                                   (job.tracks.mix_channels > 0 ? " (master channels 1-2 alone are what Premiere would hand over; muted tracks add nothing)"
                                                                : " (the export settings' Channels apply only to a scene that uses just the mix)"));
        }
        job.total_samples = (int64_t)std::llround((double)duration * job.sample_rate / (double)job.ticks_per_second);
        if (!job.video) job.ticks_per_frame = job.ticks_per_second / 25;  // audio-only pacing
    }
    if (!job.video && !job.audio) {
        c.api.rk_scene_destroy(scene);
        in.report(exID, PrSDKErrorSuite3::kEventTypeError, REFLEKT_PRODUCT_NAME, "Nothing to export: the scene uses neither the video nor the audio being exported.");
        return exportReturn_ErrLastErrorSet;
    }

    // ---- chapters ----
    auto markers = read_markers(in, rec, job.ticks_per_second);
    std::vector<rk_chapter> chapters;
    for (auto& [ch, name] : markers) {
        chapters.push_back(ch);
        chapters.back().title = name.c_str();
    }

    // ---- begin ----
    std::string out = output_path(in, rec->fileObject);
    rk_export_desc d{};
    d.struct_size = sizeof d;
    d.scene = scene;
    d.host_output_path = out.c_str();
    d.video = job.video ? &job.vi : nullptr;
    d.audio = job.audio ? ainfos.data() : nullptr;
    d.audio_count = job.audio ? (uint32_t)ainfos.size() : 0;
    d.chapters = chapters.data();
    d.chapter_count = (uint32_t)chapters.size();
    c.log(RK_LOG_INFO, "export '" + si.name + "' -> " + out + " (" + std::to_string(job.vi.width) + "x" + std::to_string(job.vi.height) +
                           ", " + std::to_string(job.total_frames) + " frames, " + (job.video ? std::string(job.format_name()) + " frames" : std::string("no video")) + ", hdr=" + hdr +
                           ", audio " + (job.audio ? audio_desc : std::string("off")) + ", " + std::to_string(chapters.size()) + " chapters)");
    rk_result r = job.begin(d);
    if (r != RK_OK) {
        std::string err = job.begin_error();
        if (err.empty()) err = "The export could not start (code " + std::to_string((int)r) + "). See the Reflekt log in %LOCALAPPDATA%\\Reflekt\\logs.";
        job.destroy();
        c.api.rk_scene_destroy(scene);
        in.report(exID, PrSDKErrorSuite3::kEventTypeError, REFLEKT_PRODUCT_NAME, err);
        return exportReturn_ErrLastErrorSet;
    }

    if (job.audio) {
        PrAudioChannelLabel mono[] = {kPrAudioChannelLabel_Discrete};
        PrAudioChannelLabel stereo[] = {kPrAudioChannelLabel_FrontLeft, kPrAudioChannelLabel_FrontRight};
        // FFmpeg's "5.1" order is FL FR FC LFE BL BR, which Premiere can produce directly.
        PrAudioChannelLabel surround[] = {kPrAudioChannelLabel_FrontLeft, kPrAudioChannelLabel_FrontRight, kPrAudioChannelLabel_FrontCenter,
                                          kPrAudioChannelLabel_LowFrequency, kPrAudioChannelLabel_BackLeft, kPrAudioChannelLabel_BackRight};
        PrAudioChannelLabel* labels = job.channels == 1 ? mono : job.channels == 6 ? surround : stereo;
        // Split: the master's own channels. A Multichannel master's channels are all discrete
        // (as a 5.1 or stereo master's speaker labels would be its own).
        std::vector<PrAudioChannelLabel> discrete((size_t)std::max(1, job.channels), kPrAudioChannelLabel_Discrete);
        if (job.tracks.split && !(job.channels == 2 && master_type == kPrAudioChannelType_Stereo) &&
            !(job.channels == 6 && master_type == kPrAudioChannelType_51))
            labels = discrete.data();
        if (in.audio->MakeAudioRenderer(exID, rec->startTime, (csSDK_uint32)job.channels, labels, kPrAudioSampleType_32BitFloat,
                                        (float)job.sample_rate, &job.audio_id) == malNoError) {
            job.audio_open = true;
            csSDK_int32 frame_blip = 0, quarter_blip = 0;
            in.audio->GetMaxBlip(job.audio_id, job.ticks_per_frame, &frame_blip);
            in.audio->GetMaxBlip(job.audio_id, job.ticks_per_second / 4, &quarter_blip);
            job.small_blip = frame_blip > 0 ? frame_blip : 4096;
            // A quarter second per call (what Premiere reports for that span, at least a
            // quarter second of samples); a refused call drops back to small_blip.
            const csSDK_int32 quarter = (csSDK_int32)(job.sample_rate / 4);
            job.max_blip = std::max({job.small_blip, quarter_blip, quarter});
            wchar_t small_env[4];  // REFLEKT_PR_SMALL_AUDIO=1: one frame's audio per call (the old way, for comparisons)
            if (GetEnvironmentVariableW(L"REFLEKT_PR_SMALL_AUDIO", small_env, 4) > 0 && small_env[0] == L'1') job.max_blip = job.small_blip;
            c.log(RK_LOG_INFO, "audio blips: " + std::to_string(frame_blip) + " samples per frame, " + std::to_string(quarter_blip) +
                                   " per quarter second; fetching up to " + std::to_string(job.max_blip) + " per call");
            job.abuf.assign(job.channels, std::vector<float>((size_t)job.max_blip));
            for (auto& m : job.mixbuf) m.assign((size_t)job.max_blip, 0.0f);
        } else {
            job.fail("Premiere could not create the audio renderer.");
        }
    }

    // ---- video ----
    bool ok = job.error.empty();
    std::string mode;
    if (ok && job.video) {
        bool pull = hdr != "none";
        wchar_t env[16];
        if (GetEnvironmentVariableW(L"REFLEKT_PR_RENDER", env, 16) > 0) pull = wcscmp(env, L"pull") == 0;
        wchar_t serial_env[4];
        job.want_audio_thread = !(GetEnvironmentVariableW(L"REFLEKT_PR_SERIAL_AUDIO", serial_env, 4) > 0 && serial_env[0] == L'1');
        if (!pull && in.util) {
            mode = "push";
            if (job.audio_open && job.want_audio_thread) mode = "push, audio on its own thread";
            ExportLoopRenderParams p{};
            p.inRenderParamsSize = sizeof p;
            p.inRenderParamsVersion = 1;
            p.inFinalPixelFormat = job.pixfmt;
            p.inStartTime = rec->startTime;
            p.inEndTime = rec->endTime;
            p.inReservedProgressPreRender = 0;
            p.inReservedProgressPostRender = 0;
            prSuiteError e = in.util->DoMultiPassExportLoop(exID, &p, 1, push_callback, &job);
            auto refused = [&] {
                return job.frames_sent == 0 && !job.aborted && (e != malNoError || job.format_refused) &&
                       (job.error.empty() || job.format_refused);
            };
            // Refused formats step down: planar 4:2:0 -> VUYA -> 8-bit BGRA; P010 -> VUYA float
            // -> 16-bit -> float BGRA, which every Premiere render path supports.
            while (refused() && (job.depth() == 16 || job.yuv() || job.yuv_float() || job.planar() || job.p010())) {
                const bool was_planar = job.planar(), was_yuv = job.yuv();
                const std::string from = job.format_name();
                if (was_planar) job.set_depth(8, true);
                else if (job.p010()) job.set_depth(16, true);
                else if (job.yuv_float()) job.set_depth(16);
                else job.set_depth(was_yuv ? 8 : 32);
                c.log(RK_LOG_WARN, "push render loop refused " + from + " frames (" + std::to_string(e) +
                                       (job.error.empty() ? "" : ": " + job.error) + "); retrying with " + job.format_name() + " frames");
                job.error.clear();
                job.format_refused = false;
                job.cancel();
                job.destroy();
                job.ex = nullptr;
                d.video = &job.vi;
                if (job.begin(d) != RK_OK) {
                    job.fail(job.begin_error());
                } else {
                    if (job.audio_open && job.samples_sent > 0) in.audio->ResetAudioToBeginning(job.audio_id);
                    job.samples_sent = 0;
                    p.inFinalPixelFormat = job.pixfmt;
                    e = in.util->DoMultiPassExportLoop(exID, &p, 1, push_callback, &job);
                }
            }
            if (e == exportReturn_Abort || e == suiteError_CompilerCompileAbort) job.aborted = true;
            job.join_audio_thread(job.aborted || !job.error.empty() || e != malNoError);
            if (job.aborted) {
            } else if (e != malNoError && job.error.empty() && job.frames_sent == 0) {
                c.log(RK_LOG_WARN, "push render loop refused (" + std::to_string(e) + "); falling back to the pull renderer");
                pull = true;
            } else if (e != malNoError && job.error.empty()) {
                job.fail("Premiere's render loop stopped (error " + std::to_string(e) + ").");
            }
        }
        while (pull && !job.aborted && job.error.empty()) {
            mode = (job.audio_open && job.want_audio_thread) ? "pull (colour-managed), audio on its own thread" : "pull (colour-managed)";
            csSDK_uint32 renderer = 0;
            if (!in.render || !in.ppix || in.render->MakeVideoRenderer(exID, &renderer, job.ticks_per_frame) != malNoError) {
                job.fail("Premiere could not create a video renderer.");
            } else {
                SequenceRender_ParamsRecExt2 p{};
                p.inRequestedPixelFormatArray = &job.pixfmt;
                p.inRequestedPixelFormatArrayCount = 1;
                p.inWidth = job.vi.width;
                p.inHeight = job.vi.height;
                p.inPixelAspectRatioNumerator = job.vi.par_num;
                p.inPixelAspectRatioDenominator = job.vi.par_den;
                p.inRenderQuality = rec->maximumRenderQuality ? kPrRenderQuality_Max : kPrRenderQuality_High;
                p.inFieldType = job.vi.field_order == RK_FIELD_TFF ? prFieldsUpperFirst : job.vi.field_order == RK_FIELD_BFF ? prFieldsLowerFirst : prFieldsNone;
                p.inDeinterlace = kPrFalse;
                p.inDeinterlaceQuality = kPrRenderQuality_High;
                p.inCompositeOnBlack = job.vi.has_alpha ? kPrFalse : kPrTrue;
                p.inPrSDKColorSpaceID = rec->exportColorSpaceID;
                p.inPrSDKLUTID = has_lut ? rec->exportLUTID : PrSDKLUTID{};
                auto last_progress = std::chrono::steady_clock::now() - std::chrono::milliseconds(100);
                for (int64_t n = job.frames_sent; n < job.total_frames && job.error.empty(); ++n) {
                    const auto now = std::chrono::steady_clock::now();
                    if (in.progress && (n == 0 || n + 1 == job.total_frames || (n & 7) == 0 || now - last_progress >= std::chrono::milliseconds(50))) {
                        last_progress = now;
                        float pct = (float)n / (float)std::max<int64_t>(1, job.total_frames);
                        prSuiteError pe = in.progress->UpdateProgressPercent(exID, pct);
                        if (pe == suiteError_ExporterSuspended) pe = in.progress->WaitForResume(exID);
                        if (pe == exportReturn_Abort) {
                            job.aborted = true;
                            break;
                        }
                    }
                    SequenceRender_GetFrameReturnRec fr{};
                    prSuiteError re = in.render->RenderColorManagedVideoFrame2(renderer, rec->startTime + n * job.ticks_per_frame, &p,
                                                                                kRenderCacheType_None, &fr);
                    if (re != malNoError || !fr.outFrame) {
                        job.fail("Premiere could not render frame " + std::to_string(n) + " (error " + std::to_string(re) + ").");
                        break;
                    }
                    bool pushed = job.push_ppix(fr.outFrame, n, 1);
                    in.ppix->Dispose(fr.outFrame);
                    if (!pushed) break;
                }
                in.render->ReleaseVideoRenderer(exID, renderer);
            }
            // 16-bit HDR frames refused (the first frame failed, or came back in another
            // format): start over with float frames, which every Premiere render path has.
            if (!(hdr != "none" && job.depth() == 16 && job.frames_sent == 0 && !job.aborted && !job.error.empty())) break;
            c.log(RK_LOG_WARN, "the colour-managed renderer refused 16-bit HDR frames (" + job.error + "); retrying with float frames");
            job.error.clear();
            job.format_refused = false;
            job.set_depth(32);
            job.join_audio_thread(true);
            job.audio_error.clear();
            job.video_done = false;
            job.video_frames = 0;
            job.cancel();
            job.destroy();
            job.ex = nullptr;
            d.video = &job.vi;
            if (job.begin(d) != RK_OK) {
                job.fail(job.begin_error());
                break;
            }
            if (job.audio_open && job.samples_sent > 0) in.audio->ResetAudioToBeginning(job.audio_id);
            job.samples_sent = 0;
        }
    }

    job.join_audio_thread(job.aborted || !job.error.empty());  // already joined after the push loop; a no-op then

    // ---- remaining audio (audio-only exports, or the tail after the last frame) ----
    if (!job.aborted && job.error.empty() && job.audio_open) {
        // A Cancel seen by GetAudio sets aborted, not error: stop on either, or this loop
        // would ask for the same audio forever and the export would never return.
        while (job.samples_sent < job.total_samples && job.error.empty() && !job.aborted) {
            if (!job.video && in.progress) {
                float pct = (float)job.samples_sent / (float)std::max<int64_t>(1, job.total_samples);
                prSuiteError pe = in.progress->UpdateProgressPercent(exID, pct);
                if (pe == suiteError_ExporterSuspended) pe = in.progress->WaitForResume(exID);
                if (pe == exportReturn_Abort) {
                    job.aborted = true;
                    break;
                }
            }
            if (!job.pull_audio_until(job.samples_sent + (int64_t)job.max_blip * 8)) break;
        }
    }
    if (job.audio_open) in.audio->ReleaseAudioRenderer(exID, job.audio_id);

    // ---- finish ----
    prMALError result = malNoError;
    if (job.aborted) {
        job.cancel();
        job.finish();  // removes the partial file
        c.log(RK_LOG_INFO, "export cancelled by the user after " + std::to_string(job.frames_sent) + " frames");
        result = exportReturn_Abort;
    } else if (!job.error.empty()) {
        job.cancel();
        job.finish();
        in.report(exID, PrSDKErrorSuite3::kEventTypeError, REFLEKT_PRODUCT_NAME, job.error);
        result = exportReturn_ErrLastErrorSet;
    } else if (job.finish() != RK_OK) {
        in.report(exID, PrSDKErrorSuite3::kEventTypeError, REFLEKT_PRODUCT_NAME, job.last_error());
        result = exportReturn_ErrLastErrorSet;
    } else {
        double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        c.log(RK_LOG_INFO, "export finished: " + std::to_string(job.frames_sent) + " frames, " + std::to_string(job.samples_sent) +
                               " audio samples in " + std::to_string(secs) + " s (" + mode + ", " +
                               std::to_string(secs > 0 ? job.frames_sent / secs : 0) + " fps incl. Premiere rendering)");
        if (auto s = job.timing_summary(); !s.empty()) c.log(RK_LOG_INFO, s);
        // Splits the host process's CPU between Premiere and Reflekt: the core logs its own
        // threads' CPU ("CPU time in Reflekt's threads"), the rest is Premiere's rendering,
        // its other threads and the drivers.
        const double process_s = (ExportJob::Timing::process_cpu_ms() - process_cpu0) / 1000;
        char buf[240];
        snprintf(buf, sizeof buf, "CPU time during the export: %.1f s for the whole process (%.1f cores on average), %.1f s of it inside Reflekt's push callbacks",
                 process_s, secs > 0 ? process_s / secs : 0.0, job.timing.callback_cpu_ms / 1000);
        c.log(RK_LOG_INFO, buf);
    }
    job.destroy();
    c.api.rk_scene_destroy(scene);
    return result;
}

}  // namespace rfx
