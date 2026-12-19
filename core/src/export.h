// Graph executor: one worker thread per encoder chain (filters + encoder; a video
// chain's filter graph runs on a second thread of its own, ahead of the encoder), a
// bounded queue in front of each (back-pressure), and a mutex per output so
// several chains can interleave packets into the same file. Network outputs
// are written by a thread of their own behind a packet queue. Each encoder is
// opened, used and freed on its chain's worker, never on the host's thread.
#pragma once

#include "context.h"
#include "frames.h"
#include "tokens.h"
#include "util.h"
#include "vuya420.h"

#include <array>
#include <atomic>
#include <filesystem>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <optional>
#include <thread>

extern "C" {
#include <libavutil/channel_layout.h>
}

namespace rk {

template <class T>
class BoundedQueue {
public:
    explicit BoundedQueue(size_t cap) : cap_(cap) {}
    // false if the queue was closed (cancel / error) before the item fit.
    bool push(T&& v) {
        std::unique_lock lk(m_);
        not_full_.wait(lk, [&] { return q_.size() < cap_ || closed_; });
        if (closed_) return false;
        q_.push_back(std::move(v));
        not_empty_.notify_one();
        return true;
    }
    // Never waits: false if full or closed.
    bool try_push(T&& v) {
        std::lock_guard lk(m_);
        if (closed_ || q_.size() >= cap_) return false;
        q_.push_back(std::move(v));
        not_empty_.notify_one();
        return true;
    }
    size_t size() {
        std::lock_guard lk(m_);
        return q_.size();
    }
    size_t capacity() const { return cap_; }
    // false once closed and drained.
    bool pop(T& out) {
        std::unique_lock lk(m_);
        not_empty_.wait(lk, [&] { return !q_.empty() || closed_; });
        if (q_.empty()) return false;
        out = std::move(q_.front());
        q_.pop_front();
        not_full_.notify_one();
        return true;
    }
    void close() {
        std::lock_guard lk(m_);
        closed_ = true;
        not_full_.notify_all();
        not_empty_.notify_all();
    }

private:
    std::mutex m_;
    std::condition_variable not_full_, not_empty_;
    std::deque<T> q_;
    size_t cap_;
    bool closed_ = false;
};

struct MuxTarget {
    const Node* muxer = nullptr;
    const Node* output = nullptr;
    std::string url;  // file path or network URL (UTF-8)
    bool is_file = true;
    bool fail_on_error = true;
    // Network output sent at the video's own pace (like a live encoder), not as fast as
    // it is encoded: live servers expect that, and MediaMTX restarts a recording that
    // gets more than 5 s ahead of the clock.
    bool realtime = false;
    AVFormatContext* oc = nullptr;
    std::mutex mu;
    bool header_written = false;
    std::atomic<bool> dead{false};  // a non-fatal network output that failed or fell behind
    struct OutputVersion {
        bool exists = false;
        std::array<uint64_t, 8> stamp{};
        bool operator==(const OutputVersion&) const = default;
    };
    std::filesystem::path output_path, staging_dir, staging_path;
    OutputVersion initial_output;
    bool created_file = false;
    int64_t final_bytes = 0;  // retained under mu when the output closes
    // Network targets get their own writer thread, so a slow or stalled server
    // can't hold up the encoders (and with them every other output).
    std::unique_ptr<BoundedQueue<PacketPtr>> packets;
    std::thread writer;
    rk_export* ex = nullptr;  // for the I/O interrupt callback
    void stop_writer() {
        if (packets) packets->close();
        if (writer.joinable()) writer.join();
    }
    ~MuxTarget();
};

struct ChainRt {
    ChainRt(bool is_video, size_t queue_depth) : video(is_video), queue(queue_depth) {}
    ~ChainRt() { av_channel_layout_uninit(&src_layout); }
    const Chain* chain = nullptr;
    bool video = true;
    // Frame properties must match what the buffer source was configured with.
    AVColorSpace src_space = AVCOL_SPC_UNSPECIFIED;
    AVColorRange src_range = AVCOL_RANGE_UNSPECIFIED;
    bool fast_vuya = false;  // host VUYA -> yuv420p converted by vuya_to_yuv420p, not the graph
    std::unique_ptr<Vuya420Converter> vuya;  // filter thread's converter, made with its first frame
    VideoFramePool vuya_pool;                // reused yuv420p frames for fallback fast_vuya chains
    AVChannelLayout src_layout{};  // may differ from the host's by a 5.1 relabel
    // Copies of the encoder's tags for the host thread (the worker owns enc).
    AVColorPrimaries src_prim = AVCOL_PRI_UNSPECIFIED;
    AVColorTransferCharacteristic src_trc = AVCOL_TRC_UNSPECIFIED;
    int host_audio = -1;  // index into rk_export::audio_in for audio chains
    GraphPtr graph;
    AVFilterContext* src = nullptr;
    AVFilterContext* sink = nullptr;
    CodecCtxPtr enc;  // opened and freed on `worker` only
    std::vector<std::pair<MuxTarget*, int>> outs;  // (target, stream index)
    BoundedQueue<FramePtr> queue;
    std::thread worker;
    std::atomic<int64_t> frames_out{0};
    std::string graph_desc;
    // Encoder options a size target replaces when the encoder opens: a value sets the option,
    // nullopt removes the scene's (e.g. a constant QP that no bitrate ceiling can bound).
    std::vector<std::pair<std::string, std::optional<std::string>>> size_opts;
    // x264 one-pass under a size target: its rates are steered between frames from what has
    // been written (see steer_size in export.cpp). Encoder thread only.
    struct SizeSteer {
        bool on = false;
        double bits = 0;      // this stream's video budget
        double secs = 0;      // the export's length
        int64_t bytes = 0;    // its packets so far
        double out_secs = 0;  // the media time they reach
        int64_t max_rate = 0;  // preset limits for capped CRF, 0 = unset
        int max_buf = 0;
    } steer;
    // Video timing totals in ms, logged when the export finishes; each is written by one thread.
    double push_wait_ms = 0;    // host thread: waiting for room in `queue`
    double filter_ms = 0;       // filter thread: buffer source + sink (the colour conversion)
    double filter_wait_ms = 0;  // filter thread: waiting for the encoder to take a frame
    double encode_ms = 0;       // encoder thread: send_frame + receive_packet + mux hand-off
    double worker_cpu_ms = 0, filter_cpu_ms = 0;  // CPU time of the encoder and filter threads, set as each ends
};

struct AudioIn {
    AudioIn() = default;
    AudioIn(const AudioIn&) = delete;
    AudioIn& operator=(const AudioIn&) = delete;
    ~AudioIn() { av_channel_layout_uninit(&layout); }
    rk_audio_info info{};
    AVChannelLayout layout{};
    std::string layout_str;
    int64_t next_pts = 0;
};

}  // namespace rk

struct rk_export {
    rk_context* ctx = nullptr;
    rk::Scene scene;
    rk::ResolvedGraph graph;
    std::string host_path;
    bool has_video = false;
    rk_stream_info video{};
    std::deque<rk::AudioIn> audio_in;  // construct in place: AVChannelLayout may own a custom map
    std::vector<rk_chapter> chapters;
    std::vector<std::string> chapter_titles;
    uint32_t flags = 0;
    rk::TokenContext tokens;  // filename tokens, reused for post-processing
    AVPixelFormat native_fmt = AV_PIX_FMT_NONE;  // set for decoded-file input
    // Two-pass size limits (Transcode only): 1 = the analysis pass, whose outputs all go to the
    // null muxer and which runs no post-processing; 2 = the real encode from its statistics.
    int pass = 0;
    std::string pass_dir;  // UTF-8 folder for the encoders' statistics files
    // Size targets: the budget is multiplied by this (Transcode lowers it to redo an export
    // that came out over its target). size_over: after export_finish, the largest
    // actual / target ratio among the files with a size target (0 = none had one).
    double size_scale = 1.0;
    double size_over = 0;
    bool redo_if_oversize = false;  // Transcode can retry a file-only job before post-processing
    // Transcode's GPU decoding device (not owned; it outlives the export), offered to an
    // encoder on the same kind of device: see share_decode_device in export.cpp.
    AVBufferRef* decode_device = nullptr;
    bool direct_vuya = false;  // host VUYA frames converted to yuv420p in the push call
    bool import_alpha = true;  // false drops unused alpha planes during host frame import
    bool import_clamp_float = false;  // float RGB host frames clamped to 0..1 on import (see the two-step RGB conversion)
    std::unique_ptr<rk::Vuya420Converter> vuya;  // the push call's converter: its threads live as long as the export
    rk::VideoFramePool frame_pool;  // buffers for the host's frames (copies and VUYA conversions)
    double push_import_ms = 0;  // host thread: copying / converting the host's frames, total
    int64_t frames_pushed = 0;

    std::vector<std::unique_ptr<rk::ChainRt>> chains;
    std::vector<std::unique_ptr<rk::MuxTarget>> targets;

    std::mutex publish_mu;  // cancellation stops at the publication commit point
    bool publishing = false;
    std::atomic<bool> cancelled{false};
    std::atomic<bool> failed{false};
    std::atomic<bool> started{false};
    std::atomic<bool> finished{false};  // export_progress may read these from another thread
    bool success = false;
    std::mutex err_mu;
    std::string error;
    std::string error_out, graph_out;
    std::chrono::steady_clock::time_point t_start;
    std::atomic<double> final_fps{0};

    void fail(const std::string& msg);
};

namespace rk {
// native_fmt: frames are pushed with export_push_frame in this FFmpeg format
// (Transcode's decoded frames) instead of the host formats in d->video.
// pass / pass_dir: see rk_export::pass. decode_device: see rk_export::decode_device.
rk_result export_begin(rk_context* ctx, const rk_export_desc* d, rk_export** out, AVPixelFormat native_fmt = AV_PIX_FMT_NONE, int pass = 0,
                       const std::string& pass_dir = {}, AVBufferRef* decode_device = nullptr, double size_scale = 1.0,
                       const std::string& input_path = {});
rk_result export_push_video(rk_export* ex, const rk_video_frame* f);
rk_result export_push_frame(rk_export* ex, FramePtr f);  // one decoded frame, for every video chain
rk_result export_push_audio_frame(rk_export* ex, uint32_t idx, FramePtr f);  // one converted fltp frame
rk_result export_push_audio(rk_export* ex, uint32_t idx, const float* const* planes, int32_t n);
rk_result export_finish(rk_export* ex);
void export_cancel(rk_export* ex);
void export_progress(rk_export* ex, rk_progress* p);
void export_destroy(rk_export* ex);
}  // namespace rk
