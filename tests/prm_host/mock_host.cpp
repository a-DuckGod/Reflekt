// reflekt-prm-harness: loads the real Reflekt.prm and drives it like Premiere Pro /
// Media Encoder would, through mock implementations of the SDK suites it uses.
// This catches crashes and protocol mistakes before the plug-in ever runs in Premiere.
// It cannot prove Premiere-specific behaviour (pixel row order, colour handling).
//
//   reflekt-prm-harness <Reflekt.prm> <scene.json> <output> [--frames N] [--pull] [--cancel-after N]
//                       [--audio mono|stereo|5.1|none] [--video none] [--deep]
//                       [--refuse-vuya] [--refuse-420] [--deliver-bgra] [--size WxH] [--fps N] [--max-audio N]
//   --refuse-420    the push loop fails when asked for planar 4:2:0
//   --max-audio N   GetAudio fails for more than N samples per call, and its position still moves
//   --refuse-vuya   the push loop fails when asked for VUYA or planar 4:2:0 (as an older host might)
//   --deliver-bgra  the push loop hands over BGRA whatever was asked for
//   --fast          draw 8 frames once and hand out copies (the exporter becomes the limit)
//   --audio-latency MS   every GetAudio call takes MS ms (Premiere's ~32 ms per quarter second)
//   --audio-fail-at N    GetAudio fails once at sample N, and its position still moves
//   --zero-fps-param     the frame-rate param reads 0 at export time (a broken preset)
//   --expect-error TEXT  the export must be refused with a message containing TEXT
//   --master N           the sequence has a Multichannel audio master of N channels; channel c
//                        carries a 220*(c+1) Hz tone (as every channel does here)
//   --silent A,B,...     master channels A, B, ... (1-based) are silent, as Premiere renders the
//                        channels of a muted track (or of the tracks left out by a solo)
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

#include <windows.h>
#undef ReportEvent

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr PrTime kTicks = 254016000000LL;

// ---------------------------------------------------------------- options
struct Opts {
    std::wstring prm, out;
    std::string scene_path;
    int frames = 60, cancel_after = -1;
    bool pull = false, deep = false, video = true, refuse_vuya = false, refuse_420 = false, deliver_bgra = false, fast = false;
    bool refuse_16u_pull = false;  // --refuse-16u-pull: the colour-managed renderer fails when asked for 16-bit BGRA
    int max_audio = 0;  // --max-audio N: GetAudio fails above N samples (and still moves on)
    int audio_latency_ms = 0;
    int64_t audio_fail_at = -1;
    int64_t audio_abort_at = -1;  // --audio-abort-at S: GetAudio reports Cancel from sample S on (progress never does)
    std::string audio = "stereo";
    bool zero_fps = false;
    std::string expect_error;
    int master = 0;  // --master N: Multichannel audio master of N channels (0 = a stereo master)
    std::vector<int> silent;  // --silent A,B: 0-based master channels rendered silent
    int width = 640, height = 360;
    PrTime tpf = kTicks / 30;
} g;

int g_frames_rendered = 0;
PrPixelFormat g_last_format = PrPixelFormat_BGRA_4444_8u;
std::atomic<bool> g_cancel_requested{false};
std::string g_last_error;

std::wstring widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }
std::string utf16_to_utf8(const prUTF16Char* s) {
    std::string out;
    for (; s && *s; ++s) out += (char)(*s < 128 ? *s : '?');
    return out;
}
void put_u16(const std::string& s, prUTF16Char* dst, size_t cap) {
    size_t i = 0;
    for (; i < s.size() && i + 1 < cap; ++i) dst[i] = (prUTF16Char)(unsigned char)s[i];
    dst[i] = 0;
}

// ---------------------------------------------------------------- params
struct Param {
    exParamType type = exParamType_undefined;
    exParamValues v{};
    std::vector<char> arb;
    std::vector<std::pair<exOneParamValueRec, std::string>> constrained;
    std::string name;
};
std::map<std::string, Param> g_params;
std::vector<std::string> g_order;

void add_std(const char* id, exParamType t, exOneParamValueRec val) {
    Param p;
    p.type = t;
    p.v.value = val;
    g_params[id] = p;
    g_order.push_back(id);
}

PrSDKExportParamSuite make_param_suite() {
    PrSDKExportParamSuite s{};
    s.SetParamsVersion = [](csSDK_uint32, csSDK_int32) {};
    s.GetParamsVersion = [](csSDK_uint32) -> csSDK_int32 { return 1; };
    s.AddMultiGroup = [](csSDK_uint32, csSDK_int32* idx) -> prSuiteError { *idx = 0; return malNoError; };
    s.AddParamGroup = [](csSDK_uint32, csSDK_int32, const exParamIdentifier, const exParamIdentifier id, const prUTF16Char* name, csSDK_int32,
                         csSDK_int32, csSDK_int32) -> prSuiteError {
        Param p;
        p.type = exParamType_group;
        p.name = utf16_to_utf8(name);
        g_params[id] = p;
        return malNoError;
    };
    s.AddParam = [](csSDK_uint32, csSDK_int32, const exParamIdentifier, const exNewParamInfo* info) -> prSuiteError {
        Param p;
        p.type = info->paramType;
        p.v = info->paramValues;
        if (p.v.arbData && p.v.arbDataSize > 0) p.arb.assign((char*)p.v.arbData, (char*)p.v.arbData + p.v.arbDataSize);
        g_params[info->identifier] = p;
        g_order.push_back(info->identifier);
        return malNoError;
    };
    s.GetParamValue = [](csSDK_uint32, csSDK_int32, const exParamIdentifier id, exParamValues* out) -> prSuiteError {
        auto it = g_params.find(id);
        if (it == g_params.end()) return suiteError_InvalidParms;
        *out = it->second.v;
        return malNoError;
    };
    s.ChangeParam = [](csSDK_uint32, csSDK_int32, const exParamIdentifier id, const exParamValues* v) -> prSuiteError {
        auto it = g_params.find(id);
        if (it == g_params.end()) return suiteError_InvalidParms;
        it->second.v = *v;
        return malNoError;
    };
    s.SetParamName = [](csSDK_uint32, csSDK_int32, const exParamIdentifier id, const prUTF16Char* n) -> prSuiteError {
        g_params[id].name = utf16_to_utf8(n);
        return malNoError;
    };
    s.SetParamDescription = [](csSDK_uint32, csSDK_int32, const exParamIdentifier, const prUTF16Char*) -> prSuiteError { return malNoError; };
    s.ClearConstrainedValues = [](csSDK_uint32, csSDK_int32, const exParamIdentifier id) -> prSuiteError {
        g_params[id].constrained.clear();
        return malNoError;
    };
    s.AddConstrainedValuePair = [](csSDK_uint32, csSDK_int32, const exParamIdentifier id, const exOneParamValueRec* v, const prUTF16Char* n) -> prSuiteError {
        g_params[id].constrained.push_back({*v, utf16_to_utf8(n)});
        return malNoError;
    };
    s.SetArbData = [](csSDK_uint32, csSDK_int32, const exParamIdentifier id, csSDK_int32 size, void* data) -> prSuiteError {
        auto it = g_params.find(id);
        if (it == g_params.end()) return suiteError_InvalidParms;
        it->second.arb.assign((char*)data, (char*)data + size);
        return malNoError;
    };
    s.GetArbData = [](csSDK_uint32, csSDK_int32, const exParamIdentifier id, csSDK_int32* size, void* data) -> prSuiteError {
        auto it = g_params.find(id);
        if (it == g_params.end()) return suiteError_InvalidParms;
        if (!data) {
            *size = (csSDK_int32)it->second.arb.size();
            return malNoError;
        }
        memcpy(data, it->second.arb.data(), std::min<size_t>(*size, it->second.arb.size()));
        return malNoError;
    };
    return s;
}

PrSDKExportStdParamSuite make_std_suite() {
    PrSDKExportStdParamSuite s{};
    s.AddStandardParams = [](csSDK_uint32, PrSDKStdParamType t) {
        exOneParamValueRec v{};
        if (t == SDKStdParams_Video) {
            // Premiere 26 starts the standard params at 720x480 / 25 fps, whatever the source is,
            // and adds a codec popup and a quality slider.
            v.intValue = 720; add_std(ADBEVideoWidth, exParamType_int, v);
            v.intValue = 480; add_std(ADBEVideoHeight, exParamType_int, v);
            v = {}; v.timeValue = kTicks / 25; add_std(ADBEVideoFPS, exParamType_ticksFrameRate, v);
            v = {}; v.intValue = -1; add_std(ADBEVideoCodec, exParamType_int, v);
            v = {}; v.intValue = 100; add_std("ADBEVideoQuality", exParamType_int, v);
            v = {}; v.ratioValue.numerator = 1; v.ratioValue.denominator = 1; add_std(ADBEVideoAspect, exParamType_ratio, v);
            v = {}; v.intValue = prFieldsNone; add_std(ADBEVideoFieldType, exParamType_int, v);
        } else if (t == SDKStdParams_Audio) {
            // Premiere 26: the rate is an *int* param and the channel param holds a channel *count* (5.1 = 6).
            v = {}; v.intValue = 48000; add_std(ADBEAudioRatePerSecond, exParamType_int, v);
            v = {}; v.intValue = g.audio == "mono" ? 1 : g.audio == "5.1" ? 6 : 2;
            add_std(ADBEAudioNumChannels, exParamType_int, v);
        }
    };
    s.PostProcessParamNames = [](csSDK_uint32, PrAudioChannelType) {};
    s.QueryOutputSettings = [](csSDK_uint32, exQueryOutputSettingsRec* r) {
        r->outVideoWidth = g.width;
        r->outVideoHeight = g.height;
        r->outVideoFrameRate = g.tpf;
    };
    s.MakeParamSummary = [](csSDK_uint32, prBool, prBool, prBool, prUTF16Char* v, prUTF16Char* a) {
        put_u16("video", v, 256);
        put_u16("audio", a, 256);
    };
    return s;
}

// ---------------------------------------------------------------- frames
struct FakePPix {
    std::vector<char> data;
    int w, h, rowbytes;
    PrPixelFormat fmt;
};

// Picture: top half red, bottom half blue (+ a frame-dependent stripe). Stored
// bottom-up, which is what Reflekt.prm assumes Premiere delivers for BGRA.
// A 64x64 patch at (20, h/2+20) holds a green outside the RGB gamut: Y/U/V 145/54/34,
// as in a real test clip. In VUYA it is delivered as is (Premiere's own YUV); in RGB
// formats it arrives clipped, as Premiere would clip it.
constexpr int kPatchY = 145, kPatchU = 54, kPatchV = 34;
bool in_patch(int x, int y) { return x >= 20 && x < 84 && y >= g.height / 2 + 20 && y < g.height / 2 + 84; }

// Rec.709 video-range YUV of the test picture at (x, y); the patch keeps its raw values.
void picture_yuv(int x, int y, int frame, int& Y, int& U, int& V) {
    float r = y < g.height / 2 ? 1.f : 0.f, gg = 0.f, b = y < g.height / 2 ? 0.f : 1.f;
    if (x == frame % g.width) gg = 1.f;
    Y = (int)std::lround(16 + 219 * (0.2126f * r + 0.7152f * gg + 0.0722f * b));
    U = (int)std::lround(128 + 224 * (-0.1146f * r - 0.3854f * gg + 0.5f * b));
    V = (int)std::lround(128 + 224 * (0.5f * r - 0.4542f * gg - 0.0458f * b));
    if (in_patch(x, y)) { Y = kPatchY; U = kPatchU; V = kPatchV; }
}

// Planar 4:2:0 (YV12 709): Y, then V, then U, top-down; GetYUV420PlanarBuffers hands out
// each plane's address and row step. Chroma is taken from the top-left pixel of each 2x2.
PPixHand make_planar420(int frame) {
    auto* p = new FakePPix{{}, g.width, g.height, g.width + 32, PrPixelFormat_YUV_420_MPEG2_FRAME_PICTURE_PLANAR_8u_709};
    g_last_format = p->fmt;
    const int cw = g.width / 2, ch = g.height / 2, crb = cw + 16;
    p->data.assign((size_t)p->rowbytes * g.height + 2 * (size_t)crb * ch, 0);
    auto* y_plane = reinterpret_cast<unsigned char*>(p->data.data());
    auto* v_plane = y_plane + (size_t)p->rowbytes * g.height;
    auto* u_plane = v_plane + (size_t)crb * ch;
    for (int y = 0; y < g.height; ++y)
        for (int x = 0; x < g.width; ++x) {
            int Y, U, V;
            picture_yuv(x, y, frame, Y, U, V);
            y_plane[(size_t)y * p->rowbytes + x] = (unsigned char)Y;
            if (!(x & 1) && !(y & 1)) {
                u_plane[(size_t)(y / 2) * crb + x / 2] = (unsigned char)U;
                v_plane[(size_t)(y / 2) * crb + x / 2] = (unsigned char)V;
            }
        }
    return reinterpret_cast<PPixHand>(p);
}

// P010 709, as Premiere 26 hands it out (round 11): top-down Y plane, then interleaved
// Cb,Cr at half height, 10-bit values in the top bits, one stride for both planes, plus a
// spare row at the end. Same picture as make_planar420, at 10 bits.
PPixHand make_p010(int frame) {
    auto* p = new FakePPix{{}, g.width, g.height, g.width * 2 + 64, PrPixelFormat_YUV_420_MPEG4_FRAME_PICTURE_BIPLANAR_10u_as16u_709};
    g_last_format = p->fmt;
    p->data.assign((size_t)p->rowbytes * (g.height + g.height / 2 + 1), 0);
    auto* y_plane = reinterpret_cast<uint16_t*>(p->data.data());
    auto* c_plane = reinterpret_cast<uint16_t*>(p->data.data() + (size_t)p->rowbytes * g.height);
    const size_t row = p->rowbytes / 2;
    for (int y = 0; y < g.height; ++y)
        for (int x = 0; x < g.width; ++x) {
            int Y, U, V;
            picture_yuv(x, y, frame, Y, U, V);
            y_plane[y * row + x] = (uint16_t)((Y * 4) << 6);
            if (!(x & 1) && !(y & 1)) {
                c_plane[(y / 2) * row + x] = (uint16_t)((U * 4) << 6);
                c_plane[(y / 2) * row + x + 1] = (uint16_t)((V * 4) << 6);
            }
        }
    return reinterpret_cast<PPixHand>(p);
}

PPixHand make_ppix_slow(PrPixelFormat fmt, int frame);
FakePPix* as_fake(PPixHand h);

// --fast: draw 8 frames once and hand out copies, so the host renders about as fast as
// Premiere does on a simple sequence (~1 ms) and the exporter's own pipeline is the limit.
PPixHand make_ppix(PrPixelFormat fmt, int frame) {
    if (!g.fast) return make_ppix_slow(fmt, frame);
    static std::map<std::pair<PrPixelFormat, int>, std::unique_ptr<FakePPix>> cache;
    auto& slot = cache[{fmt, frame % 8}];
    if (!slot) slot.reset(as_fake(make_ppix_slow(fmt, frame % 8)));
    g_last_format = fmt;
    return reinterpret_cast<PPixHand>(new FakePPix(*slot));
}

PPixHand make_ppix_slow(PrPixelFormat fmt, int frame) {
    if (fmt == PrPixelFormat_YUV_420_MPEG2_FRAME_PICTURE_PLANAR_8u_709) return make_planar420(frame);
    if (fmt == PrPixelFormat_YUV_420_MPEG4_FRAME_PICTURE_BIPLANAR_10u_as16u_709) return make_p010(frame);
    auto* p = new FakePPix{{}, g.width, g.height, 0, fmt};
    const bool vuya_f = fmt == PrPixelFormat_VUYA_4444_32f_709;
    int bpp = fmt == PrPixelFormat_BGRA_4444_32f || vuya_f ? 16 : fmt == PrPixelFormat_BGRA_4444_16u ? 8 : 4;
    const bool vuya = fmt == PrPixelFormat_VUYA_4444_8u_709;
    g_last_format = fmt;
    p->rowbytes = g.width * bpp + 64;  // padding, like real PPixes may have
    p->data.assign((size_t)p->rowbytes * g.height, 0);
    for (int y = 0; y < g.height; ++y) {
        int mem_row = g.height - 1 - y;  // bottom-up
        char* row = p->data.data() + (size_t)mem_row * p->rowbytes;
        for (int x = 0; x < g.width; ++x) {
            float r = y < g.height / 2 ? 1.f : 0.f, gg = 0.f, b = y < g.height / 2 ? 0.f : 1.f;
            if (x == frame % g.width) gg = 1.f;
            if (in_patch(x, y)) { r = 0.f; gg = 216.f / 255.f; b = 0.f; }  // the patch clipped to RGB
            if (vuya) {  // Rec.709, video range, bytes V U Y A
                int Y, U, V;
                picture_yuv(x, y, frame, Y, U, V);
                unsigned char* px = reinterpret_cast<unsigned char*>(row) + x * 4;
                px[0] = (unsigned char)V; px[1] = (unsigned char)U; px[2] = (unsigned char)Y; px[3] = 255;
                continue;
            }
            if (vuya_f) {  // Rec.709 float, V U Y A: Y 0..1, U/V -0.5..0.5
                int Y, U, V;
                picture_yuv(x, y, frame, Y, U, V);
                float* px = reinterpret_cast<float*>(row) + x * 4;
                px[0] = (V - 128) / 224.f; px[1] = (U - 128) / 224.f; px[2] = (Y - 16) / 219.f; px[3] = 1.f;
                continue;
            }
            float px[4] = {b, gg, r, 1.f};
            for (int c = 0; c < 4; ++c) {
                if (bpp == 4) row[x * 4 + c] = (char)(unsigned char)(px[c] * 255);
                else if (bpp == 8) reinterpret_cast<uint16_t*>(row)[x * 4 + c] = (uint16_t)(px[c] * 32768);
                else reinterpret_cast<float*>(row)[x * 4 + c] = px[c];
            }
        }
    }
    return reinterpret_cast<PPixHand>(p);
}
FakePPix* as_fake(PPixHand h) { return reinterpret_cast<FakePPix*>(h); }

PrSDKPPixSuite make_ppix_suite() {
    PrSDKPPixSuite s{};
    s.Dispose = [](PPixHand h) -> prSuiteError { delete as_fake(h); return malNoError; };
    s.GetPixels = [](PPixHand h, PrPPixBufferAccess, char** out) -> prSuiteError { *out = as_fake(h)->data.data(); return malNoError; };
    s.GetBounds = [](PPixHand h, prRect* r) -> prSuiteError {
        r->left = r->top = 0;
        r->right = as_fake(h)->w;
        r->bottom = as_fake(h)->h;
        return malNoError;
    };
    s.GetRowBytes = [](PPixHand h, csSDK_int32* rb) -> prSuiteError { *rb = as_fake(h)->rowbytes; return malNoError; };
    s.GetPixelFormat = [](PPixHand h, PrPixelFormat* f) -> prSuiteError { *f = as_fake(h)->fmt; return malNoError; };
    return s;
}

PrSDKExporterUtilitySuite make_util_suite() {
    PrSDKExporterUtilitySuite s{};
    s.DoMultiPassExportLoop = [](csSDK_uint32, const ExportLoopRenderParams* p, csSDK_uint32, PrSDKMultipassExportLoopFrameCompletionFunction fn,
                                 void* data) -> prSuiteError {
        if (g.pull) return suiteError_NotImplemented;  // force the plug-in's pull fallback
        if (g.refuse_vuya && (p->inFinalPixelFormat == PrPixelFormat_VUYA_4444_8u_709 || p->inFinalPixelFormat == PrPixelFormat_VUYA_4444_32f_709))
            return suiteError_RenderInvalidPixelFormat;
        if ((g.refuse_420 || g.refuse_vuya) && (p->inFinalPixelFormat == PrPixelFormat_YUV_420_MPEG2_FRAME_PICTURE_PLANAR_8u_709 ||
                                                p->inFinalPixelFormat == PrPixelFormat_YUV_420_MPEG4_FRAME_PICTURE_BIPLANAR_10u_as16u_709))
            return suiteError_RenderInvalidPixelFormat;
        int frames = (int)((p->inEndTime - p->inStartTime) / g.tpf);
        for (int f = 0; f < frames; ++f) {
            if (f == g.cancel_after) g_cancel_requested = true;  // user pressed Cancel: renders now report Abort
            // Premiere's loop stops on its own too, a little later (audio may all be fetched by then).
            if (g.cancel_after >= 0 && f >= g.cancel_after + 5) return exportReturn_Abort;
            // Exercise the repeat path: frame 10 is delivered once with repeat count 2.
            csSDK_uint32 repeat = (f == 10 && frames > 12) ? 2 : 1;
            PPixHand pix = make_ppix(g.deliver_bgra ? PrPixelFormat_BGRA_4444_8u : p->inFinalPixelFormat, f);
            prSuiteError e = fn(0, (csSDK_uint32)f, repeat, pix, data);
            delete as_fake(pix);
            g_frames_rendered += repeat;
            if (e != malNoError) return e;
            f += (int)repeat - 1;
        }
        return malNoError;
    };
    s.ReportIntermediateProgressForRepeatedVideoFrame = [](csSDK_uint32, csSDK_uint32) -> prSuiteError { return malNoError; };
    s.ReportEvent = [](csSDK_uint32, csSDK_uint32 type, const prUTF16Char* t, const prUTF16Char* d) -> prSuiteError {
        g_last_error = utf16_to_utf8(d);
        fprintf(stderr, "[host event %u] %s: %s\n", type, utf16_to_utf8(t).c_str(), g_last_error.c_str());
        return malNoError;
    };
    return s;
}

PrSDKSequenceRenderSuite make_render_suite() {
    PrSDKSequenceRenderSuite s{};
    s.MakeVideoRenderer = [](csSDK_uint32, csSDK_uint32* id, PrTime) -> prSuiteError { *id = 7; return malNoError; };
    s.ReleaseVideoRenderer = [](csSDK_uint32, csSDK_uint32) -> prSuiteError { return malNoError; };
    s.RenderColorManagedVideoFrame2 = [](csSDK_uint32, PrTime t, SequenceRender_ParamsRecExt2* p, PrRenderCacheType,
                                         SequenceRender_GetFrameReturnRec* r) -> prSuiteError {
        if (g.refuse_16u_pull && p->inRequestedPixelFormatArray[0] == PrPixelFormat_BGRA_4444_16u) return suiteError_RenderInvalidPixelFormat;
        r->outFrame = make_ppix(p->inRequestedPixelFormatArray[0], (int)(t / g.tpf));
        r->repeatCount = 1;
        g_frames_rendered++;
        return malNoError;
    };
    return s;
}

// ---------------------------------------------------------------- audio
int g_channels = 2;
int64_t g_audio_pos = 0;
std::mutex g_audio_mu;
std::vector<DWORD> g_audio_threads;  // threads GetAudio was called on
std::atomic<int> g_audio_aborts{0};  // calls answered with Abort under --audio-abort-at
PrSDKSequenceAudioSuite make_audio_suite() {
    PrSDKSequenceAudioSuite s{};
    s.MakeAudioRenderer = [](csSDK_uint32, PrTime, csSDK_uint32 n, PrAudioChannelLabel*, PrAudioSampleType, float, csSDK_uint32* id) -> prSuiteError {
        g_channels = (int)n;
        g_audio_pos = 0;
        *id = 3;
        return malNoError;
    };
    s.ReleaseAudioRenderer = [](csSDK_uint32, csSDK_uint32) -> prSuiteError { return malNoError; };
    s.GetAudio = [](csSDK_uint32, csSDK_uint32 count, float** buf, char) -> prSuiteError {
        if (g_cancel_requested) return exportReturn_Abort;
        if (g.audio_abort_at >= 0 && g_audio_pos + (int64_t)count > g.audio_abort_at) {
            // An exporter that ignores this and asks again would spin forever: fail loudly instead.
            if (++g_audio_aborts > 1000) {
                printf("FAIL GetAudio was called %d times after it reported Cancel\n", g_audio_aborts.load());
                fflush(stdout);
                ExitProcess(1);
            }
            return exportReturn_Abort;
        }
        {
            std::lock_guard lk(g_audio_mu);
            const DWORD tid = GetCurrentThreadId();
            if (std::find(g_audio_threads.begin(), g_audio_threads.end(), tid) == g_audio_threads.end()) g_audio_threads.push_back(tid);
        }
        if (g.audio_latency_ms > 0) Sleep((DWORD)g.audio_latency_ms);
        if (g.audio_fail_at >= 0 && g_audio_pos + (int64_t)count > g.audio_fail_at) {  // once
            g.audio_fail_at = -1;
            g_audio_pos += count / 2;
            return suiteError_Fail;
        }
        if (g.max_audio > 0 && (int)count > g.max_audio) {  // refused, but the position moves anyway (worst case)
            g_audio_pos += count / 2;
            return suiteError_Fail;
        }
        for (int c = 0; c < g_channels; ++c) {
            const bool quiet = std::find(g.silent.begin(), g.silent.end(), c) != g.silent.end();
            for (csSDK_uint32 i = 0; i < count; ++i)
                buf[c][i] = quiet ? 0.0f : (float)(0.2 * sin(2 * 3.14159265 * 220.0 * (c + 1) * (double)(g_audio_pos + i) / 48000.0));
        }
        g_audio_pos += count;
        return malNoError;
    };
    s.GetMaxBlip = [](csSDK_uint32, PrTime, csSDK_int32* m) -> prSuiteError { *m = 1600; return malNoError; };
    s.ResetAudioToBeginning = [](csSDK_uint32) -> prSuiteError { g_audio_pos = 0; return malNoError; };
    return s;
}

// ---------------------------------------------------------------- misc suites
PrSDKExportFileSuite make_file_suite() {
    PrSDKExportFileSuite s{};
    s.GetPlatformPath = [](csSDK_uint32, csSDK_int32* len, prUTF16Char* out) -> prSuiteError {
        *len = (csSDK_int32)g.out.size();
        if (out) {
            memcpy(out, g.out.c_str(), g.out.size() * 2);
            out[g.out.size()] = 0;
        }
        return malNoError;
    };
    return s;
}

PrSDKExportProgressSuite make_progress_suite() {
    PrSDKExportProgressSuite s{};
    s.UpdateProgressPercent = [](csSDK_uint32, float) -> prSuiteError {
        return (g.cancel_after >= 0 && g_frames_rendered >= g.cancel_after) ? exportReturn_Abort : malNoError;
    };
    s.WaitForResume = [](csSDK_uint32) -> prSuiteError { return malNoError; };
    return s;
}

PrSDKMarkerSuite make_marker_suite() {
    PrSDKMarkerSuite s{};
    s.GetMarkerCount = [](PrTimelineID, csSDK_uint32* n) -> prSuiteError { *n = 2; return malNoError; };
    s.GetMarkerNameSize = [](PrTimelineID, csSDK_uint32, size_t* sz) -> prSuiteError { *sz = 16 * sizeof(prUTF16Char); return malNoError; };
    s.GetMarkerName = [](PrTimelineID, csSDK_uint32 i, PrMemoryPtr* out) -> prSuiteError {
        put_u16(i == 0 ? "Intro" : "Second", reinterpret_cast<prUTF16Char*>(*out), 16);
        return malNoError;
    };
    s.GetMarkerStartTime = [](PrTimelineID, csSDK_uint32 i, PrTime* t) -> prSuiteError { *t = i == 0 ? 0 : g.tpf * (g.frames / 2); return malNoError; };
    s.GetMarkerDuration = [](PrTimelineID, csSDK_uint32, PrTime* d) -> prSuiteError { *d = 0; return malNoError; };
    return s;
}

PrSDKTimeSuite make_time_suite() {
    PrSDKTimeSuite s{};
    s.GetTicksPerSecond = [](PrTime* t) -> prSuiteError { *t = kTicks; return malNoError; };
    return s;
}
PrSDKErrorSuite3 make_error_suite() {
    PrSDKErrorSuite3 s{};
    s.SetEventStringUnicode = [](csSDK_uint32, prUTF16Char*, prUTF16Char* d) -> prSuiteError {
        g_last_error = utf16_to_utf8(d);
        return malNoError;
    };
    return s;
}
PrSDKWindowSuite make_window_suite() {
    PrSDKWindowSuite s{};
    s.GetMainWindow = []() -> prWnd { return nullptr; };
    return s;
}
PrSDKMemoryManagerSuite make_memory_suite() {
    PrSDKMemoryManagerSuite s{};
    s.NewPtrClear = [](csSDK_uint32 n) -> PrMemoryPtr { return (PrMemoryPtr)calloc(1, n); };
    s.NewPtr = [](csSDK_uint32 n) -> PrMemoryPtr { return (PrMemoryPtr)malloc(n); };
    s.PrDisposePtr = [](PrMemoryPtr p) { free(p); };
    return s;
}
std::string g_colorspace_name;
PrSDKStringSuite make_string_suite() {
    PrSDKStringSuite s{};
    s.AllocateFromUTF8 = [](const prUTF8Char* in, PrSDKString* out) -> prSuiteError {
        g_colorspace_name = reinterpret_cast<const char*>(in);
        memset(out, 0, sizeof *out);
        return malNoError;
    };
    return s;
}
PrSDKExportInfoSuite make_info_suite() {
    PrSDKExportInfoSuite s{};
    s.GetExportSourceInfo = [](csSDK_uint32, PrExportSourceInfoSelector sel, PrParam* out) -> prSuiteError {
        memset(out, 0, sizeof *out);
        switch (sel) {
            case kExportInfo_AudioChannelsType: out->mInt32 = g.master > 0 ? kPrAudioChannelType_MaxChannel : kPrAudioChannelType_Stereo; break;
            case kExportInfo_NumAudioChannels: out->mInt32 = g.master > 0 ? g.master : 2; break;
            case kExportInfo_VideoWidth: out->mInt32 = g.width; break;
            case kExportInfo_VideoHeight: out->mInt32 = g.height; break;
            case kExportInfo_VideoFrameRate: out->mInt64 = g.tpf; break;
            case kExportInfo_PixelAspectNumerator: out->mInt32 = 1; break;
            case kExportInfo_PixelAspectDenominator: out->mInt32 = 1; break;
            case kExportInfo_VideoFieldType: out->mInt32 = prFieldsNone; break;
            default: break;
        }
        return malNoError;
    };
    return s;
}

// ---------------------------------------------------------------- SPBasic
std::map<std::string, void*> g_suites;
SPBasicSuite make_basic() {
    SPBasicSuite b{};
    b.AcquireSuite = [](const char* name, int, const void** out) -> SPErr {
        auto it = g_suites.find(name);
        if (it == g_suites.end()) return kSPSuiteNotFoundError;
        *out = it->second;
        return kSPNoError;
    };
    b.ReleaseSuite = [](const char*, int) -> SPErr { return kSPNoError; };
    return b;
}
SPBasicSuite g_basic;
SPBasicSuite* get_basic() { return &g_basic; }

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: reflekt-prm-harness <Reflekt.prm> <scene.json> <output> [--frames N] [--pull] [--cancel-after N] [--audio mono|stereo|5.1|none] [--video none] [--deep]\n");
        return 2;
    }
    g.prm = widen(argv[1]);
    g.scene_path = argv[2];
    g.out = widen(argv[3]);
    for (int i = 4; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--frames") g.frames = atoi(argv[++i]);
        else if (a == "--size") sscanf_s(argv[++i], "%dx%d", &g.width, &g.height);
        else if (a == "--fps") g.tpf = kTicks / atoi(argv[++i]);
        else if (a == "--pull") g.pull = true;
        else if (a == "--deep") g.deep = true;
        else if (a == "--cancel-after") g.cancel_after = atoi(argv[++i]);
        else if (a == "--audio") g.audio = argv[++i];
        else if (a == "--video") g.video = std::string(argv[++i]) != "none";
        else if (a == "--refuse-vuya") g.refuse_vuya = true;
        else if (a == "--refuse-420") g.refuse_420 = true;
        else if (a == "--refuse-16u-pull") g.refuse_16u_pull = true;
        else if (a == "--max-audio") g.max_audio = atoi(argv[++i]);
        else if (a == "--deliver-bgra") g.deliver_bgra = true;
        else if (a == "--fast") g.fast = true;
        else if (a == "--audio-latency") g.audio_latency_ms = atoi(argv[++i]);
        else if (a == "--audio-fail-at") g.audio_fail_at = _atoi64(argv[++i]);
        else if (a == "--audio-abort-at") g.audio_abort_at = _atoi64(argv[++i]);
        else if (a == "--zero-fps-param") g.zero_fps = true;
        else if (a == "--expect-error") g.expect_error = argv[++i];
        else if (a == "--master") g.master = atoi(argv[++i]);
        else if (a == "--silent")
            for (const char* p = argv[++i]; *p;) {
                g.silent.push_back(atoi(p) - 1);
                while (*p && *p != ',') ++p;
                if (*p == ',') ++p;
            }
    }

    static auto ps = make_param_suite();
    static auto ss = make_std_suite();
    static auto info = make_info_suite();
    static auto fs = make_file_suite();
    static auto pr = make_progress_suite();
    static auto ut = make_util_suite();
    static auto au = make_audio_suite();
    static auto rs = make_render_suite();
    static auto px = make_ppix_suite();
    static PrSDKPPix2Suite px2{};
    px2.GetSize = [](PPixHand h, size_t* size) -> prSuiteError { *size = as_fake(h)->data.size(); return malNoError; };
    px2.GetYUV420PlanarBuffers = [](PPixHand h, PrPPixBufferAccess, char** y, csSDK_uint32* yrb, char** u, csSDK_uint32* urb, char** v,
                                    csSDK_uint32* vrb) -> prSuiteError {
        FakePPix* p = as_fake(h);
        if (p->fmt == PrPixelFormat_YUV_420_MPEG4_FRAME_PICTURE_BIPLANAR_10u_as16u_709) {  // luma and interleaved chroma; no third plane
            *y = p->data.data();
            *u = *y + (size_t)p->rowbytes * p->h;
            *yrb = *urb = (csSDK_uint32)p->rowbytes;
            *v = nullptr;
            *vrb = 0;
            return malNoError;
        }
        if (p->fmt != PrPixelFormat_YUV_420_MPEG2_FRAME_PICTURE_PLANAR_8u_709) return suiteError_Fail;
        const int crb = p->w / 2 + 16;
        *y = p->data.data();
        *yrb = (csSDK_uint32)p->rowbytes;
        *v = *y + (size_t)p->rowbytes * p->h;
        *vrb = (csSDK_uint32)crb;
        *u = *v + (size_t)crb * (p->h / 2);
        *urb = (csSDK_uint32)crb;
        return malNoError;
    };
    static auto mk = make_marker_suite();
    static auto tm = make_time_suite();
    static auto er = make_error_suite();
    static auto wn = make_window_suite();
    static auto mm = make_memory_suite();
    static auto st = make_string_suite();
    g_suites = {{kPrSDKExportParamSuite, &ps}, {kPrExportStdParamSuite, &ss}, {kPrSDKExportInfoSuite, &info}, {kPrSDKExportFileSuite, &fs},
                {kPrSDKExportProgressSuite, &pr}, {kPrSDKExporterUtilitySuite, &ut}, {kPrSDKSequenceAudioSuite, &au},
                {kPrSDKSequenceRenderSuite, &rs}, {kPrSDKPPixSuite, &px}, {kPrSDKPPix2Suite, &px2}, {kPrSDKMarkerSuite, &mk},
                {kPrSDKTimeSuite, &tm}, {kPrSDKErrorSuite, &er}, {kPrSDKWindowSuite, &wn}, {kPrSDKMemoryManagerSuite, &mm},
                {kPrSDKStringSuite, &st}};
    g_basic = make_basic();

    HMODULE m = LoadLibraryExW(g.prm.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!m) { fprintf(stderr, "cannot load plug-in (%lu)\n", GetLastError()); return 3; }
    auto entry = reinterpret_cast<PREMPLUGENTRY (*)(csSDK_int32, exportStdParms*, void*, void*)>(GetProcAddress(m, "xSDKExport"));
    if (!entry) { fprintf(stderr, "xSDKExport not exported\n"); return 3; }

    exportStdParms std{};
    std.interfaceVer = EXPORTMOD_VERSION;
    std.getSPBasicSuite = get_basic;
    int failures = 0;
    auto check = [&](bool ok, const char* what) {
        printf("%s %s\n", ok ? "PASS" : "FAIL", what);
        if (!ok) ++failures;
    };

    exExporterInfoRec info_rec{};
    check(entry(exSelStartup, &std, &info_rec, nullptr) == malNoError, "exSelStartup");
    check(utf16_to_utf8(info_rec.fileTypeName) == "Reflekt" && info_rec.interfaceVersion == EXPORTMOD_VERSION, "format registered as 'Reflekt'");

    exExporterInstanceRec inst{};
    inst.exporterPluginID = 1;
    check(entry(exSelBeginInstance, &std, &inst, nullptr) == malNoError && inst.privateData, "exSelBeginInstance");

    // Put the requested scene into the (private) store the plug-in reads, before params are generated.
    exGenerateDefaultParamRec gen{1, inst.privateData, info_rec.fileType};
    check(entry(exSelGenerateDefaultParams, &std, &gen, nullptr) == malNoError, "exSelGenerateDefaultParams");
    check(g_params.count("RFLKScene") && g_params.count(ADBEVideoWidth) && g_params.count(ADBEAudioNumChannels), "scene + standard params created");
    check(g_params[ADBEVideoWidth].v.value.intValue == g.width && g_params[ADBEVideoHeight].v.value.intValue == g.height &&
              g_params[ADBEVideoFPS].v.value.timeValue == g.tpf,
          "video defaults follow the source, not 720x480/25");
    check(g_params[ADBEVideoCodec].v.hidden && g_params["ADBEVideoQuality"].v.hidden, "unused codec/quality params hidden");

    exPostProcessParamsRec pp{1, inst.privateData, info_rec.fileType, 1, 1, 0};
    check(entry(exSelPostProcessParams, &std, &pp, nullptr) == malNoError, "exSelPostProcessParams");

    // Select the scene under test by its dropdown entry (the store was seeded by the test script).
    std::ifstream sf(g.scene_path, std::ios::binary);
    std::stringstream ss2;
    ss2 << sf.rdbuf();
    std::string scene_text = ss2.str();
    std::string want_name;
    {
        size_t p = scene_text.find("\"name\"");
        size_t q1 = scene_text.find('"', scene_text.find(':', p) + 1), q2 = scene_text.find('"', q1 + 1);
        want_name = scene_text.substr(q1 + 1, q2 - q1 - 1);
    }
    bool found = false;
    for (auto& [v, n] : g_params["RFLKScene"].constrained)
        if (n == want_name) {
            g_params["RFLKScene"].v.value.intValue = v.intValue;
            found = true;
        }
    printf("scene list: %zu entries\n", g_params["RFLKScene"].constrained.size());
    check(found, "scene is listed in the Scene dropdown");
    exParamChangedRec ch{};
    ch.exporterPluginID = 1;
    ch.privateData = inst.privateData;
    strcpy_s(ch.changedParamIdentifier, "RFLKScene");
    check(entry(exSelValidateParamChanged, &std, &ch, nullptr) == malNoError, "exSelValidateParamChanged (scene picked)");
    check(!g_params["RFLKSnapshot"].arb.empty(), "scene snapshot stored with the settings");
    printf("summary: %s\n", utf16_to_utf8(g_params["RFLKSummary"].v.paramString).c_str());

    // A scene saved by Reflekt Studio while the export settings are open must appear after Refresh.
    {
        size_t before = g_params["RFLKScene"].constrained.size();
        wchar_t store[MAX_PATH] = {};
        GetEnvironmentVariableW(L"REFLEKT_STORE_DIR", store, MAX_PATH);
        std::wstring added = std::wstring(store) + L"\\scenes\\0a000000-0000-4000-8000-0000000000ff.json";
        std::string text = scene_text;
        size_t idp = text.find("\"id\"");
        size_t q1 = text.find('"', text.find(':', idp) + 1), q2 = text.find('"', q1 + 1);
        text.replace(q1 + 1, q2 - q1 - 1, "0a000000-0000-4000-8000-0000000000ff");
        size_t np = text.find("\"name\"");
        size_t n1 = text.find('"', text.find(':', np) + 1), n2 = text.find('"', n1 + 1);
        text.replace(n1 + 1, n2 - n1 - 1, "Added while open");
        { std::ofstream(added, std::ios::binary) << text; }
        exParamButtonRec btn{};
        btn.exporterPluginID = 1;
        btn.privateData = inst.privateData;
        strcpy_s(btn.buttonParamIdentifier, "RFLKRefresh");
        entry(exSelParamButton, &std, &btn, nullptr);
        bool listed = false;
        for (auto& [v, n] : g_params["RFLKScene"].constrained) listed |= n == "Added while open";
        check(listed && g_params["RFLKScene"].constrained.size() == before + 1, "a scene added while open appears after Refresh");
        DeleteFileW(added.c_str());
    }

    exParamSummaryRec sum{};
    sum.exporterPluginID = 1;
    sum.privateData = inst.privateData;
    check(entry(exSelGetParamSummary, &std, &sum, nullptr) == malNoError, "exSelGetParamSummary");
    printf("bitrate summary: %s\n", utf16_to_utf8(sum.bitrateSummary).c_str());

    exQueryExportFileExtensionRec ext{};
    ext.exporterPluginID = 1;
    ext.privateData = inst.privateData;
    check(entry(exSelQueryExportFileExtension, &std, &ext, nullptr) == malNoError, "exSelQueryExportFileExtension");
    printf("extension: %s\n", utf16_to_utf8(ext.outFileExtension).c_str());

    exQueryOutputSettingsRec qos{};
    qos.exporterPluginID = 1;
    qos.privateData = inst.privateData;
    qos.inExportVideo = qos.inExportAudio = 1;
    check(entry(exSelQueryOutputSettings, &std, &qos, nullptr) == malNoError, "exSelQueryOutputSettings");

    exValidateOutputSettingsRec vos{1, inst.privateData, info_rec.fileType};
    check(entry(exSelValidateOutputSettings, &std, &vos, nullptr) == malNoError, "exSelValidateOutputSettings");

    exQueryExportColorSpaceRec cs{};
    cs.exporterPluginID = 1;
    cs.privateData = inst.privateData;
    check(entry(exSelQueryExportColorSpace, &std, &cs, nullptr) == malNoError && !g_colorspace_name.empty(), "exSelQueryExportColorSpace");
    printf("colour space: %s\n", g_colorspace_name.c_str());

    exDoExportRec2 ex{};
    ex.exporterPluginID = 1;
    ex.privateData = inst.privateData;
    ex.fileType = info_rec.fileType;
    ex.exportVideo = g.video;
    ex.exportAudio = g.audio != "none";
    ex.startTime = 0;
    ex.endTime = g.tpf * g.frames;
    ex.timelineData = 1;
    ex.maximumRenderQuality = g.deep;
    if (g.zero_fps) g_params[ADBEVideoFPS].v.value.timeValue = 0;
    prMALError r = entry(exSelExport2, &std, &ex, nullptr);
    printf("export returned %d, frames rendered by host %d, audio samples %lld\n", (int)r, g_frames_rendered, (long long)g_audio_pos);
    printf("audio fetched on %zu thread(s)\n", g_audio_threads.size());
    const char* fmt = g_last_format == PrPixelFormat_BGRA_4444_32f ? "BGRA 32f"
                      : g_last_format == PrPixelFormat_BGRA_4444_16u ? "BGRA 16u"
                      : g_last_format == PrPixelFormat_VUYA_4444_8u_709 ? "VUYA 8u"
                      : g_last_format == PrPixelFormat_VUYA_4444_32f_709 ? "VUYA 32f"
                      : g_last_format == PrPixelFormat_YUV_420_MPEG4_FRAME_PICTURE_BIPLANAR_10u_as16u_709 ? "P010 10u"
                      : g_last_format == PrPixelFormat_YUV_420_MPEG2_FRAME_PICTURE_PLANAR_8u_709 ? "YUV420 8u"
                                                                         : "BGRA 8u";
    printf("render format: %s\n", g_frames_rendered ? fmt : "none");
    if (!g.expect_error.empty()) {
        check(r != malNoError, "export refused");
        check(g_last_error.find(g.expect_error) != std::string::npos, ("refusal names the problem (got: " + g_last_error + ")").c_str());
    } else if (g.cancel_after >= 0 || g.audio_abort_at >= 0) {
        check(r == exportReturn_Abort, "export reports user cancel");
        check(g_last_error.empty(), ("cancel shows no error message" + (g_last_error.empty() ? std::string() : " (got: " + g_last_error + ")")).c_str());
    }
    else check(r == malNoError, ("exSelExport2" + (g_last_error.empty() ? std::string() : " (" + g_last_error + ")")).c_str());

    check(entry(exSelEndInstance, &std, &inst, nullptr) == malNoError, "exSelEndInstance");
    check(entry(exSelShutdown, &std, nullptr, nullptr) == malNoError, "exSelShutdown");
    printf("%s\n", failures ? "HARNESS FAILED" : "HARNESS OK");
    return failures ? 1 : 0;
}
