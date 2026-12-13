// Wire format between a host plug-in and reflekt-encoder.exe, the encoder in a process of
// its own. A crash in FFmpeg, an encoder library or a GPU driver then ends that process,
// not the host: the plug-in sees a closed pipe and fails the export with a message.
//
// Channels (all named after one random base, so nothing is inherited from the host):
//   \\.\pipe\<base>-v     control and video: Begin and Finish (one Reply each), PushVideo
//                         (no reply; a PushError message comes back if the core refuses a frame)
//   \\.\pipe\<base>-a     audio: PushAudio; one reply each (its own pipe, so audio keeps
//                         flowing while video waits for room)
//   Local\<base>-frame    shared memory: a small table, then `slots` frame slots
//   Local\<base>-slots    semaphore counting the free slots
//   Local\<base>-cancel   event: set by the plug-in to cancel (works while a push waits)
//
// The host writes a frame into a free slot and sends its number; it does not wait for the
// encoder process to take it, so the two work side by side, as the host and the core's own
// threads do in-process. The encoder process gives the slot back once the core is done with
// it. With every slot in use the host waits: that is the core's back-pressure reaching it.
//
// VUYA32F, YUV420P8, YUV420P10 and P010 frames go into a slot in the core's own layout
// (RK_FRAME_SHARED_LAYOUT: Premiere's float VUYA converted by the very function the core
// uses, include/reflekt/vuya32f.h), and the core reads them where they are. So such a frame
// is written once, on the host's thread, as in-process, and the encoder process copies
// nothing. Other formats are copied as they come and imported by the core as usual.
#pragma once

#include <reflekt/reflekt.h>
#include <reflekt/vuya32f.h>

#include <windows.h>

#include <algorithm>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace rkipc {

enum class Msg : uint32_t { Begin = 1, PushVideo, PushAudio, Finish, Reply, PushError };

struct Header {
    uint32_t type;
    uint32_t size;  // payload bytes that follow
};

// Begin: payload is a UTF-8 JSON object:
//   {"host","store","scene" (the scene's JSON text),"output","video":{...,"slots","slotBytes"}|null,
//    "audio":{...}|null,"chapters":[...]}
// Reply and PushError: payload is int32 result (rk_result) followed by UTF-8 error text (may be empty).

struct VideoMsg {  // the frame itself is in slot `slot` of the shared memory
    int64_t pts;
    uint32_t slot;
    uint32_t planes;
    uint32_t offsets[4];  // from the start of the slot
    int32_t strides[4];   // always positive here: rows are written top-down
    uint32_t shared;      // 1: RK_FRAME_SHARED_LAYOUT
};

struct AudioMsg {  // followed by channels * samples floats, one channel after another
    int32_t samples;
    int32_t channels;
};

inline bool write_all(HANDLE h, const void* data, size_t size) {
    const char* p = static_cast<const char*>(data);
    while (size > 0) {
        DWORD done = 0;
        if (!WriteFile(h, p, (DWORD)std::min<size_t>(size, 1u << 20), &done, nullptr) || done == 0) return false;
        p += done;
        size -= done;
    }
    return true;
}

inline bool read_all(HANDLE h, void* data, size_t size) {
    char* p = static_cast<char*>(data);
    while (size > 0) {
        DWORD done = 0;
        if (!ReadFile(h, p, (DWORD)std::min<size_t>(size, 1u << 20), &done, nullptr) || done == 0) return false;
        p += done;
        size -= done;
    }
    return true;
}

inline bool send(HANDLE h, Msg type, const void* payload, size_t size) {
    const Header head{(uint32_t)type, (uint32_t)size};
    return write_all(h, &head, sizeof head) && (size == 0 || write_all(h, payload, size));
}

inline bool receive(HANDLE h, Msg& type, std::vector<char>& payload) {
    Header head{};
    if (!read_all(h, &head, sizeof head) || head.size > (256u << 20)) return false;
    type = (Msg)head.type;
    payload.resize(head.size);
    return head.size == 0 || read_all(h, payload.data(), head.size);
}

inline bool send_reply(HANDLE h, int32_t result, const std::string& error) {
    std::vector<char> p(sizeof result + error.size());
    memcpy(p.data(), &result, sizeof result);
    memcpy(p.data() + sizeof result, error.data(), error.size());
    return send(h, Msg::Reply, p.data(), p.size());
}

// ---- how a host frame of each rk_pixel_format is laid out (values of the enum in reflekt.h) ----
inline int plane_count(int pix) { return pix == 5 || pix == 6 ? 3 : pix == 7 ? 2 : 1; }  // YUV420P8/10: 3, P010: 2
inline int plane_rows(int pix, int height, int plane) { return plane == 0 || plane_count(pix) == 1 ? height : (height + 1) / 2; }
inline int plane_row_bytes(int pix, int width, int plane) {
    switch (pix) {
        case 0: case 3: return width * 4;         // BGRA8, VUYA8
        case 1: return width * 8;                 // BGRA16
        case 2: case 4: return width * 16;        // BGRA32F, VUYA32F
        case 5: return plane == 0 ? width : (width + 1) / 2;
        case 6: return (plane == 0 ? width : (width + 1) / 2) * 2;
        case 7: return plane == 0 ? width * 2 : (width + 1) / 2 * 4;  // P010: Cb and Cr interleaved
    }
    return 0;
}
inline size_t frame_bytes(int pix, int width, int height) {
    size_t n = 0;
    for (int p = 0; p < plane_count(pix); ++p) n += (size_t)plane_row_bytes(pix, width, p) * plane_rows(pix, height, p);
    return n;
}

// ---- the shared memory: a table, then the slots ----
constexpr uint32_t kMaxSlots = 16;
constexpr size_t kTableBytes = 4096;
struct SlotTable {
    volatile LONG busy[kMaxSlots];  // 1 while the host fills a slot or the core still holds it
};

inline size_t align_up(size_t v, size_t a) { return (v + a - 1) / a * a; }

// Where the planes of one frame go in a slot. Rows of 64-byte multiples, like the core's own
// frame buffers, so FFmpeg's SIMD code reads them at full speed.
struct SlotLayout {
    int planes = 0;
    bool shared = false;  // RK_FRAME_SHARED_LAYOUT
    int row_bytes[4] = {}, rows[4] = {};
    uint32_t offsets[4] = {};
    int32_t strides[4] = {};
    size_t bytes = 0;  // one slot, page-aligned
};

inline SlotLayout slot_layout(int pix, int width, int height) {
    SlotLayout l;
    if (pix == 4) {  // VUYA32F -> 16-bit Y, U, V, A planes, as the core imports it
        l.planes = 4;
        l.shared = true;
        for (int p = 0; p < 4; ++p) {
            l.row_bytes[p] = width * 2;
            l.rows[p] = height;
        }
    } else {
        l.planes = plane_count(pix);
        l.shared = pix == 5 || pix == 6 || pix == 7;  // YUV420P8, YUV420P10, P010: already the core's layout
        for (int p = 0; p < l.planes; ++p) {
            l.row_bytes[p] = plane_row_bytes(pix, width, p);
            l.rows[p] = plane_rows(pix, height, p);
        }
    }
    size_t offset = 0;
    for (int p = 0; p < l.planes; ++p) {
        l.offsets[p] = (uint32_t)offset;
        l.strides[p] = (int32_t)align_up((size_t)l.row_bytes[p], 64);
        offset = align_up(offset + (size_t)l.strides[p] * l.rows[p], 64);
    }
    l.bytes = align_up(offset, 4096);
    return l;
}

// As many frames as the core queues for this size (core/src/export.cpp video_queue_depth,
// 256 MB of frames, 2 to 8), plus the one the host is writing and the one being encoded.
inline uint32_t slot_count(size_t slot_bytes) {
    const size_t queued = std::clamp<size_t>((256ull << 20) / std::max<size_t>(slot_bytes, 1), 2, 8);
    if (const char* e = getenv("REFLEKT_OOP_SLOTS")) {  // EXPERIMENT (benchmark only), removed before merging
        const int n = atoi(e);
        if (n >= 2) return (uint32_t)std::min<size_t>((size_t)n, kMaxSlots);
    }
    return (uint32_t)std::min<size_t>(queued + 2, kMaxSlots);
}

// ---- host side: fills slots and sends them ----
class FrameSender {
public:
    enum class Status { Ok, BadFrame, Refused, Cancelled, Lost };

    FrameSender() = default;
    FrameSender(const FrameSender&) = delete;
    FrameSender& operator=(const FrameSender&) = delete;
    ~FrameSender() {
        if (mem_) UnmapViewOfFile(mem_);
        if (mapping_) CloseHandle(mapping_);
        if (sem_) CloseHandle(sem_);
    }

    // Before the encoder process starts. False (with `error`) when the memory can't be had.
    bool create(const std::wstring& base, int pix, int width, int height, std::string& error) {
        pix_ = pix;
        width_ = width;
        height_ = height;
        layout_ = slot_layout(pix, width, height);
        slots_ = slot_count(layout_.bytes);
        const unsigned long long total = kTableBytes + (unsigned long long)layout_.bytes * slots_;
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, (DWORD)(total >> 32), (DWORD)total,
                                      (L"Local\\" + base + L"-frame").c_str());
        mem_ = mapping_ ? static_cast<unsigned char*>(MapViewOfFile(mapping_, FILE_MAP_WRITE, 0, 0, 0)) : nullptr;
        sem_ = CreateSemaphoreW(nullptr, (LONG)slots_, (LONG)slots_, (L"Local\\" + base + L"-slots").c_str());
        if (!mem_ || !sem_) {
            error = "could not allocate the shared frame memory (" + std::to_string(total >> 20) + " MB)";
            return false;
        }
        return true;
    }
    uint32_t slots() const { return slots_; }
    size_t slot_bytes() const { return layout_.bytes; }

    // Writes `f` into a free slot and sends it on `pipe`. Waits for a slot (back-pressure),
    // returning early if `process` ends or `cancel` is set. Refused: the encoder process
    // reported an earlier frame refused; `error` holds its message. `fill_seconds` (if given)
    // gets the time spent writing the frame.
    Status push(HANDLE pipe, HANDLE process, HANDLE cancel, const rk_video_frame& f, std::string& error, double* fill_seconds = nullptr) {
        if (refused_) {
            error = refused_error_;
            return Status::Refused;
        }
        if (Status s = poll(pipe, error); s != Status::Ok) return s;
        const HANDLE waits[3] = {sem_, process, cancel};
        switch (WaitForMultipleObjects(cancel ? 3 : 2, waits, FALSE, INFINITE)) {
            case WAIT_OBJECT_0: break;
            case WAIT_OBJECT_0 + 2: return Status::Cancelled;
            default: return Status::Lost;
        }
        auto* table = reinterpret_cast<SlotTable*>(mem_);
        uint32_t slot = 0;
        while (slot < slots_ && InterlockedCompareExchange(&table->busy[slot], 1, 0) != 0) ++slot;
        if (slot == slots_) return Status::Lost;  // the semaphore said one was free: the table is wrong
        LARGE_INTEGER t0{}, t1{}, freq{};
        QueryPerformanceCounter(&t0);
        unsigned char* base = mem_ + kTableBytes + (size_t)slot * layout_.bytes;
        VideoMsg m{};
        m.pts = f.pts;
        m.slot = slot;
        m.planes = (uint32_t)layout_.planes;
        m.shared = layout_.shared ? 1 : 0;
        for (int p = 0; p < layout_.planes; ++p) {
            m.offsets[p] = layout_.offsets[p];
            m.strides[p] = layout_.strides[p];
        }
        if (pix_ == 4) {  // VUYA32F: convert while writing, as the core would
            if (!f.planes[0] || std::abs(f.strides[0]) < width_ * 16) return bad_frame(slot, error);
            for (int y = 0; y < height_; ++y) {
                auto row = [&](int p) { return reinterpret_cast<uint16_t*>(base + layout_.offsets[p] + (size_t)y * layout_.strides[p]); };
                rkpix::vuya32f_row(reinterpret_cast<const float*>(f.planes[0] + (ptrdiff_t)y * f.strides[0]), row(0), row(1), row(2), row(3), width_);
            }
        } else {
            for (int p = 0; p < layout_.planes; ++p) {
                if (!f.planes[p] || std::abs(f.strides[p]) < layout_.row_bytes[p]) return bad_frame(slot, error);
                // Top row first whatever the host's row order (a negative stride walks upwards).
                for (int y = 0; y < layout_.rows[p]; ++y)
                    memcpy(base + layout_.offsets[p] + (size_t)y * layout_.strides[p], f.planes[p] + (ptrdiff_t)y * f.strides[p], (size_t)layout_.row_bytes[p]);
            }
        }
        QueryPerformanceCounter(&t1);
        QueryPerformanceFrequency(&freq);
        if (fill_seconds) *fill_seconds += double(t1.QuadPart - t0.QuadPart) / double(freq.QuadPart);
        if (!send(pipe, Msg::PushVideo, &m, sizeof m)) return Status::Lost;
        return Status::Ok;
    }

    // After Finish was sent: reads up to the Finish reply. A refusal reported on the way wins.
    Status finish_reply(HANDLE pipe, int32_t& result, std::string& error) {
        for (;;) {
            Msg type{};
            std::vector<char> data;
            if (!receive(pipe, type, data) || data.size() < sizeof(int32_t)) return Status::Lost;
            int32_t r = 0;
            memcpy(&r, data.data(), sizeof r);
            if (type == Msg::PushError) {
                note_refusal(r, data);
                continue;
            }
            if (type != Msg::Reply) return Status::Lost;
            result = refused_ ? refused_result_ : r;
            error = refused_ ? refused_error_ : std::string(data.data() + sizeof r, data.size() - sizeof r);
            return Status::Ok;
        }
    }
    int32_t refused_result() const { return refused_result_; }

private:
    Status bad_frame(uint32_t slot, std::string& error) {
        InterlockedExchange(&reinterpret_cast<SlotTable*>(mem_)->busy[slot], 0);
        ReleaseSemaphore(sem_, 1, nullptr);
        error = "Bad video frame from the host: missing plane or stride too small.";
        return Status::BadFrame;
    }
    void note_refusal(int32_t r, const std::vector<char>& data) {
        if (refused_) return;
        refused_ = true;
        refused_result_ = r;
        refused_error_.assign(data.data() + sizeof r, data.size() - sizeof r);
    }
    // Reads any refusal the encoder process has sent, without waiting.
    Status poll(HANDLE pipe, std::string& error) {
        DWORD avail = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr)) return Status::Lost;
        if (avail < sizeof(Header)) return Status::Ok;
        Msg type{};
        std::vector<char> data;
        if (!receive(pipe, type, data) || type != Msg::PushError || data.size() < sizeof(int32_t)) return Status::Lost;
        int32_t r = 0;
        memcpy(&r, data.data(), sizeof r);
        note_refusal(r, data);
        error = refused_error_;
        return Status::Refused;
    }

    HANDLE mapping_ = nullptr, sem_ = nullptr;
    unsigned char* mem_ = nullptr;
    SlotLayout layout_;
    uint32_t slots_ = 0;
    int pix_ = 0, width_ = 0, height_ = 0;
    bool refused_ = false;
    int32_t refused_result_ = 0;
    std::string refused_error_;
};

// ---- encoder side: the slots as the core sees them ----
class FrameSlots {
public:
    FrameSlots() = default;
    FrameSlots(const FrameSlots&) = delete;
    FrameSlots& operator=(const FrameSlots&) = delete;
    ~FrameSlots() {
        if (mem_) UnmapViewOfFile(mem_);
        if (mapping_) CloseHandle(mapping_);
        if (sem_) CloseHandle(sem_);
    }
    bool open(const std::wstring& base, uint32_t slots, size_t slot_bytes) {
        if (slots == 0 || slots > kMaxSlots || slot_bytes == 0) return false;
        slots_ = slots;
        slot_bytes_ = slot_bytes;
        mapping_ = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, (L"Local\\" + base + L"-frame").c_str());
        mem_ = mapping_ ? static_cast<unsigned char*>(MapViewOfFile(mapping_, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0)) : nullptr;
        sem_ = OpenSemaphoreW(SEMAPHORE_MODIFY_STATE | SYNCHRONIZE, FALSE, (L"Local\\" + base + L"-slots").c_str());
        for (uint32_t i = 0; i < slots; ++i) refs_[i] = {this, i};
        return mem_ && sem_;
    }
    uint32_t slots() const { return slots_; }
    const uint8_t* slot(uint32_t i) const { return mem_ + kTableBytes + (size_t)i * slot_bytes_; }
    // Gives slot i back to the host (any thread).
    void release(uint32_t i) {
        InterlockedExchange(&reinterpret_cast<SlotTable*>(mem_)->busy[i], 0);
        ReleaseSemaphore(sem_, 1, nullptr);
    }
    // For rk_video_frame::release with RK_FRAME_KEEP_REFERENCE.
    void* release_user(uint32_t i) { return &refs_[i]; }
    static void RK_CALL release_frame(void* user, const rk_video_frame*) {
        auto* r = static_cast<Ref*>(user);
        r->owner->release(r->index);
    }

private:
    struct Ref {
        FrameSlots* owner;
        uint32_t index;
    };
    HANDLE mapping_ = nullptr, sem_ = nullptr;
    unsigned char* mem_ = nullptr;
    uint32_t slots_ = 0;
    size_t slot_bytes_ = 0;
    Ref refs_[kMaxSlots] = {};
};

}  // namespace rkipc
