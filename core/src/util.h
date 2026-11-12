// Small shared helpers: UTF-8 <-> wide strings, FFmpeg RAII, error strings.
#pragma once

#include <memory>
#include <new>
#include <string>
#include <string_view>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
}

namespace rk {

std::wstring widen(std::string_view utf8);
std::string narrow(std::wstring_view wide);
// For Win32 and std::filesystem calls, which stop at MAX_PATH: a long path comes back
// absolute with the \\?\ prefix, a short one unchanged. (FFmpeg does this itself when it
// opens a file, so an export to a long path works; our own calls on that file must too.)
std::wstring long_path(const std::wstring& path);

inline std::string av_err(int err) {
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(err, buf, sizeof buf);
    return buf;
}

struct FrameDeleter { void operator()(AVFrame* f) const { av_frame_free(&f); } };
struct PacketDeleter { void operator()(AVPacket* p) const { av_packet_free(&p); } };
struct CodecCtxDeleter { void operator()(AVCodecContext* c) const { avcodec_free_context(&c); } };
struct GraphDeleter { void operator()(AVFilterGraph* g) const { avfilter_graph_free(&g); } };
struct DictDeleter { void operator()(AVDictionary* d) const { av_dict_free(&d); } };

using FramePtr = std::unique_ptr<AVFrame, FrameDeleter>;
using PacketPtr = std::unique_ptr<AVPacket, PacketDeleter>;
using CodecCtxPtr = std::unique_ptr<AVCodecContext, CodecCtxDeleter>;
using GraphPtr = std::unique_ptr<AVFilterGraph, GraphDeleter>;

inline FramePtr make_frame() { return FramePtr(av_frame_alloc()); }
inline PacketPtr make_packet() { return PacketPtr(av_packet_alloc()); }

// For allocations whose failure can only mean out of memory, on paths that run inside a try
// (export_begin, the Transcode worker, the C API guards): throws std::bad_alloc instead of
// handing back a null pointer the next line would dereference.
template <class T>
T* checked(T* p) {
    if (!p) throw std::bad_alloc();
    return p;
}

// Error carrying a stable code (used by findings and rk_export_last_error).
struct Error {
    int code = 0;  // rk_result value
    std::string message;
};

}  // namespace rk
