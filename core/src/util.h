// Small shared helpers: UTF-8 <-> wide strings, FFmpeg RAII, error strings.
#pragma once

#include <memory>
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

// Error carrying a stable code (used by findings and rk_export_last_error).
struct Error {
    int code = 0;  // rk_result value
    std::string message;
};

}  // namespace rk
