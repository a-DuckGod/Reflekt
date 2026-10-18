// The export: Premiere/AME renders frames and audio, the core encodes them.
//
// Video comes either from the push loop (Exporter Utility Suite: Premiere drives
// rendering in parallel and calls us per finished frame - fastest) or, for HDR
// scenes, from the colour-managed pull renderer (Sequence Render Suite), the only
// API that takes the export colour space. If the push loop is refused, we fall
// back to pull. Audio is pulled in step with the video so both streams advance
// together. Markers become chapters.
#include "render.h"

#include "params.h"

#include <reflekt/product_config.h>

#include <windows.h>

#include <chrono>
#include <cmath>
#include <numeric>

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
    int channels = 2;
    double sample_rate = 48000;
    int64_t total_samples = 0, samples_sent = 0;
    csSDK_int32 max_blip = 4096;
    std::vector<std::vector<float>> abuf;

    std::string error;
    bool aborted = false;

    explicit ExportJob(Instance& i, exDoExportRec2* r, bool lut) : in(i), rec(r), has_lut(lut), c(core()) {}

    void log(rk_log_level l, const std::string& m) const { c.log(l, m); }

    bool fail(const std::string& m) {
        if (error.empty()) error = m;
        return false;
    }

    // 8-bit SDR asks for Rec.709 VUYA: Premiere hands over its own YUV, so nothing is
    // clipped to RGB gamut (saturated or super-white source values survive) and neither
    // side spends CPU on a YUV->RGB->YUV round trip.
    void set_depth(int bits, bool yuv = false) {
        if (bits == 8 && yuv) {
            pixfmt = PrPixelFormat_VUYA_4444_8u_709;
            vi.pixel_format = RK_PIX_VUYA8;
            return;
        }
        pixfmt = bits == 32 ? PrPixelFormat_BGRA_4444_32f : bits == 16 ? PrPixelFormat_BGRA_4444_16u : PrPixelFormat_BGRA_4444_8u;
        vi.pixel_format = bits == 32 ? RK_PIX_BGRA32F : bits == 16 ? RK_PIX_BGRA16 : RK_PIX_BGRA8;
    }
    int depth() const { return pixfmt == PrPixelFormat_BGRA_4444_32f ? 32 : pixfmt == PrPixelFormat_BGRA_4444_16u ? 16 : 8; }
    bool yuv() const { return pixfmt == PrPixelFormat_VUYA_4444_8u_709; }
    const char* format_name() const { return yuv() ? "VUYA 709" : depth() == 32 ? "BGRA float" : depth() == 16 ? "BGRA 16" : "BGRA 8"; }
    bool format_refused = false;  // Premiere delivered another format than the one requested

    // ---- audio ----
    bool pull_audio_until(int64_t target) {
        if (!audio_open) return true;
        target = std::min(target, total_samples);
        while (samples_sent < target) {
            int n = (int)std::min<int64_t>(max_blip, target - samples_sent);
            std::vector<float*> ptrs;
            for (auto& ch : abuf) ptrs.push_back(ch.data());
            prSuiteError e = in.audio->GetAudio(audio_id, (csSDK_uint32)n, ptrs.data(), kPrFalse);
            if (e == exportReturn_Abort || e == suiteError_CompilerCompileAbort) {  // the user pressed Cancel
                aborted = true;
                return false;
            }
            if (e != malNoError) return fail("Premiere could not render audio (error " + std::to_string(e) + ").");
            std::vector<const float*> cptrs(ptrs.begin(), ptrs.end());
            rk_result r = c.api.rk_export_push_audio(ex, 0, cptrs.data(), n);
            if (r != RK_OK) return fail(c.api.rk_export_last_error(ex));
            samples_sent += n;
        }
        return true;
    }

    int64_t samples_for_frames(int64_t frames) const {
        return (int64_t)std::llround((double)frames * (double)ticks_per_frame * sample_rate / (double)ticks_per_second);
    }

    // ---- video ----
    bool push_ppix(PPixHand pix, int64_t frame_index, int repeat) {
        char* base = nullptr;
        csSDK_int32 row_bytes = 0;
        if (in.ppix->GetPixels(pix, PrPPixBufferAccess_ReadOnly, &base) != malNoError || !base)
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
        if (bottom_up) {  // first row in memory is the bottom of the picture
            f.planes[0] = reinterpret_cast<const uint8_t*>(base) + (ptrdiff_t)(h - 1) * row_bytes;
            f.strides[0] = -row_bytes;
        } else {
            f.planes[0] = reinterpret_cast<const uint8_t*>(base);
            f.strides[0] = row_bytes;
        }
        for (int i = 0; i < std::max(1, repeat); ++i) {
            f.pts = frame_index + i;
            rk_result r = c.api.rk_export_push_video(ex, &f);
            if (r == RK_E_CANCELLED) {
                aborted = true;
                return false;
            }
            if (r != RK_OK) return fail(c.api.rk_export_last_error(ex));
            ++frames_sent;
        }
        return pull_audio_until(samples_for_frames(frames_sent));
    }
};

prSuiteError push_callback(csSDK_uint32 /*pass*/, csSDK_uint32 frame, csSDK_uint32 repeat, PPixHand pix, void* data) {
    auto* job = static_cast<ExportJob*>(data);
    if (!job->push_ppix(pix, frame, (int)repeat)) return job->aborted ? exportReturn_Abort : exportReturn_InternalError;
    if (repeat > 1 && job->in.util) job->in.util->ReportIntermediateProgressForRepeatedVideoFrame(job->rec->exporterPluginID, repeat - 1);
    return malNoError;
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
    for (size_t i = 0; i < out.size(); ++i)
        if (out[i].first.end_us <= out[i].first.start_us)
            out[i].first.end_us = i + 1 < out.size() ? out[i + 1].first.start_us : end_us;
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
    ExportJob job(in, rec, has_lut);

    // ---- scene ----
    std::string scene_json = effective_scene_json(in, exID);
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
    c.api.rk_scene_load_json(c.ctx, scene_json.c_str(), &scene);

    in.time->GetTicksPerSecond(&job.ticks_per_second);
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
        auto& vi = job.vi;
        vi.struct_size = sizeof vi;
        vi.width = w.value.intValue;
        vi.height = h.value.intValue;
        vi.par_num = par.value.ratioValue.numerator > 0 ? par.value.ratioValue.numerator : 1;
        vi.par_den = par.value.ratioValue.denominator > 0 ? par.value.ratioValue.denominator : 1;
        frame_rate(job.ticks_per_second, job.ticks_per_frame, vi.fps_num, vi.fps_den);
        vi.timebase_num = vi.fps_den;
        vi.timebase_den = vi.fps_num;
        vi.field_order = field.value.intValue == prFieldsUpperFirst ? RK_FIELD_TFF : field.value.intValue == prFieldsLowerFirst ? RK_FIELD_BFF : RK_FIELD_PROGRESSIVE;
        // REFLEKT_PR_RGB=1 forces the previous BGRA path (for comparisons).
        wchar_t rgb_env[4];
        const bool force_rgb = GetEnvironmentVariableW(L"REFLEKT_PR_RGB", rgb_env, 4) > 0 && rgb_env[0] == L'1';
        job.set_depth(!deep ? 8 : hdr == "none" ? 16 : 32, !deep && hdr == "none" && !force_rgb);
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
    rk_audio_info ai{};
    const char* layout = "stereo";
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
        ai.struct_size = sizeof ai;
        ai.sample_rate = (int32_t)job.sample_rate;
        ai.channels = job.channels;
        ai.channel_layout = layout;
        ai.planar_float = 1;
        ai.track_index = -1;  // Premiere hands us the sequence mix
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
    d.audio = job.audio ? &ai : nullptr;
    d.audio_count = job.audio ? 1 : 0;
    d.chapters = chapters.data();
    d.chapter_count = (uint32_t)chapters.size();
    c.log(RK_LOG_INFO, "export '" + si.name + "' -> " + out + " (" + std::to_string(job.vi.width) + "x" + std::to_string(job.vi.height) +
                           ", " + std::to_string(job.total_frames) + " frames, " + (job.video ? std::string(job.format_name()) + " frames" : std::string("no video")) + ", hdr=" + hdr +
                           ", audio " + (job.audio ? layout : "off") + ", " + std::to_string(chapters.size()) + " chapters)");
    rk_result r = c.api.rk_export_begin(c.ctx, &d, &job.ex);
    if (r != RK_OK) {
        std::string err = job.ex ? c.api.rk_export_last_error(job.ex) : c.api.rk_context_last_error(c.ctx);
        if (err.empty()) err = "The export could not start (code " + std::to_string((int)r) + "). See the Reflekt log in %LOCALAPPDATA%\\Reflekt\\logs.";
        c.api.rk_export_destroy(job.ex);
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
        if (in.audio->MakeAudioRenderer(exID, rec->startTime, (csSDK_uint32)job.channels, labels, kPrAudioSampleType_32BitFloat,
                                        (float)job.sample_rate, &job.audio_id) == malNoError) {
            job.audio_open = true;
            in.audio->GetMaxBlip(job.audio_id, job.ticks_per_frame, &job.max_blip);
            if (job.max_blip <= 0) job.max_blip = 4096;
            job.abuf.assign(job.channels, std::vector<float>((size_t)job.max_blip));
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
        if (!pull && in.util) {
            mode = "push";
            ExportLoopRenderParams p{};
            p.inRenderParamsSize = sizeof p;
            p.inRenderParamsVersion = 1;
            p.inFinalPixelFormat = job.pixfmt;
            p.inStartTime = rec->startTime;
            p.inEndTime = rec->endTime;
            p.inReservedProgressPreRender = 0;
            p.inReservedProgressPostRender = 0;
            prSuiteError e = in.util->DoMultiPassExportLoop(exID, &p, 1, push_callback, &job);
            const bool refused = job.frames_sent == 0 && !job.aborted && (e != malNoError || job.format_refused) &&
                                 (job.error.empty() || job.format_refused);
            if (refused && (job.depth() == 16 || job.yuv())) {
                // 16-bit or VUYA refused: retry with float / 8-bit BGRA, which every Premiere render path supports.
                const bool was_yuv = job.yuv();
                c.log(RK_LOG_WARN, std::string("push render loop refused ") + job.format_name() + " frames (" + std::to_string(e) +
                                       (job.error.empty() ? "" : ": " + job.error) + "); retrying with " + (was_yuv ? "8-bit BGRA" : "32-bit float"));
                job.error.clear();
                job.format_refused = false;
                job.set_depth(was_yuv ? 8 : 32);
                c.api.rk_export_cancel(job.ex);
                c.api.rk_export_destroy(job.ex);
                job.ex = nullptr;
                d.video = &job.vi;
                if (c.api.rk_export_begin(c.ctx, &d, &job.ex) != RK_OK) {
                    job.fail(job.ex ? c.api.rk_export_last_error(job.ex) : c.api.rk_context_last_error(c.ctx));
                } else {
                    if (job.audio_open && job.samples_sent > 0) in.audio->ResetAudioToBeginning(job.audio_id);
                    job.samples_sent = 0;
                    p.inFinalPixelFormat = job.pixfmt;
                    e = in.util->DoMultiPassExportLoop(exID, &p, 1, push_callback, &job);
                }
            }
            if (e == exportReturn_Abort || e == suiteError_CompilerCompileAbort) job.aborted = true;
            else if (e != malNoError && job.error.empty() && job.frames_sent == 0) {
                c.log(RK_LOG_WARN, "push render loop refused (" + std::to_string(e) + "); falling back to the pull renderer");
                pull = true;
            } else if (e != malNoError && job.error.empty()) {
                job.fail("Premiere's render loop stopped (error " + std::to_string(e) + ").");
            }
        }
        if (pull && !job.aborted && job.error.empty()) {
            mode = "pull (colour-managed)";
            csSDK_uint32 renderer = 0;
            if (in.render->MakeVideoRenderer(exID, &renderer, job.ticks_per_frame) != malNoError) {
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
                for (int64_t n = job.frames_sent; n < job.total_frames && job.error.empty(); ++n) {
                    float pct = (float)n / (float)std::max<int64_t>(1, job.total_frames);
                    prSuiteError pe = in.progress->UpdateProgressPercent(exID, pct);
                    if (pe == suiteError_ExporterSuspended) pe = in.progress->WaitForResume(exID);
                    if (pe == exportReturn_Abort) {
                        job.aborted = true;
                        break;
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
        }
    }

    // ---- remaining audio (audio-only exports, or the tail after the last frame) ----
    if (!job.aborted && job.error.empty() && job.audio_open) {
        while (job.samples_sent < job.total_samples && job.error.empty()) {
            if (!job.video) {
                float pct = (float)job.samples_sent / (float)std::max<int64_t>(1, job.total_samples);
                prSuiteError pe = in.progress->UpdateProgressPercent(exID, pct);
                if (pe == suiteError_ExporterSuspended) pe = in.progress->WaitForResume(exID);
                if (pe == exportReturn_Abort) {
                    job.aborted = true;
                    break;
                }
            }
            job.pull_audio_until(job.samples_sent + (int64_t)job.max_blip * 8);
        }
    }
    if (job.audio_open) in.audio->ReleaseAudioRenderer(exID, job.audio_id);

    // ---- finish ----
    prMALError result = malNoError;
    if (job.aborted) {
        c.api.rk_export_cancel(job.ex);
        c.api.rk_export_finish(job.ex);  // removes the partial file
        c.log(RK_LOG_INFO, "export cancelled by the user after " + std::to_string(job.frames_sent) + " frames");
        result = exportReturn_Abort;
    } else if (!job.error.empty()) {
        c.api.rk_export_cancel(job.ex);
        c.api.rk_export_finish(job.ex);
        in.report(exID, PrSDKErrorSuite3::kEventTypeError, REFLEKT_PRODUCT_NAME, job.error);
        result = exportReturn_ErrLastErrorSet;
    } else if (c.api.rk_export_finish(job.ex) != RK_OK) {
        in.report(exID, PrSDKErrorSuite3::kEventTypeError, REFLEKT_PRODUCT_NAME, c.api.rk_export_last_error(job.ex));
        result = exportReturn_ErrLastErrorSet;
    } else {
        double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        c.log(RK_LOG_INFO, "export finished: " + std::to_string(job.frames_sent) + " frames, " + std::to_string(job.samples_sent) +
                               " audio samples in " + std::to_string(secs) + " s (" + mode + ", " +
                               std::to_string(secs > 0 ? job.frames_sent / secs : 0) + " fps incl. Premiere rendering)");
    }
    c.api.rk_export_destroy(job.ex);
    c.api.rk_scene_destroy(scene);
    return result;
}

}  // namespace rfx
