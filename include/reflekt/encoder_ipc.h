// Wire format between a host plug-in and reflekt-encoder.exe, the encoder in a process of
// its own. A crash in FFmpeg, an encoder library or a GPU driver then ends that process,
// not the host: the plug-in sees a closed pipe and fails the export with a message.
//
// Channels (all named after one random base, so nothing is inherited from the host):
//   \\.\pipe\<base>-v     control and video: Begin, PushVideo, Finish; one reply each
//   \\.\pipe\<base>-a     audio: PushAudio; one reply each (its own pipe, so audio keeps
//                         flowing while a video push waits for queue room)
//   Local\<base>-frame    shared memory holding the one video frame being pushed
//   Local\<base>-cancel   event: set by the plug-in to cancel (works while a push waits)
// A push is answered only when the core has taken the frame, so the core's back-pressure
// reaches the host exactly as it does in-process.
#pragma once

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <climits>
#include <cstring>
#include <string>
#include <vector>

namespace rkipc {

enum class Msg : uint32_t { Begin = 1, PushVideo, PushAudio, Finish, Reply };

struct Header {
    uint32_t type;
    uint32_t size;  // payload bytes that follow
};

// Begin: payload is a UTF-8 JSON object:
//   {"host","store","scene" (the scene's JSON text),"output","video":{...}|null,"audio":{...}|null,"chapters":[...]}
// Reply: payload is int32 result (rk_result) followed by UTF-8 error text (may be empty).

struct VideoMsg {  // the frame itself is in the shared memory, planes packed one after another
    int64_t pts;
    uint32_t planes;
    uint32_t offsets[4];
    int32_t strides[4];  // always positive here: rows are copied top-down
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
    // Row strides are signed ints and VideoMsg uses 32-bit offsets.
    if (width <= 0 || height <= 0 || width > INT_MAX / 16 || height == INT_MAX) return 0;
    uint64_t n = 0;
    for (int p = 0; p < plane_count(pix); ++p) n += (uint64_t)plane_row_bytes(pix, width, p) * plane_rows(pix, height, p);
    return n <= UINT32_MAX ? (size_t)n : 0;
}

}  // namespace rkipc
