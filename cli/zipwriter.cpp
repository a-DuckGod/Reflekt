#include "zipwriter.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <fstream>
#include <system_error>

namespace zipw {

namespace {
const std::array<uint32_t, 256>& table() {
    static const std::array<uint32_t, 256> t = [] {
        std::array<uint32_t, 256> x{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            x[i] = c;
        }
        return x;
    }();
    return t;
}

void put16(std::string& s, uint16_t v) {
    s += (char)(v & 0xff);
    s += (char)(v >> 8);
}
void put32(std::string& s, uint32_t v) {
    put16(s, (uint16_t)(v & 0xffff));
    put16(s, (uint16_t)(v >> 16));
}

// MS-DOS date and time of now (local time), as ZIP stores them.
void dos_now(uint16_t& date, uint16_t& time) {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    const int year = std::max(0, tm.tm_year - 80);
    date = (uint16_t)((year << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday);
    time = (uint16_t)((tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2));
}
}  // namespace

uint32_t crc32(const void* data, size_t size, uint32_t crc) {
    const auto& t = table();
    const auto* p = static_cast<const unsigned char*>(data);
    crc = ~crc;
    for (size_t i = 0; i < size; ++i) crc = t[(crc ^ p[i]) & 0xff] ^ (crc >> 8);
    return ~crc;
}

void Writer::add(const std::string& name, const std::string& data) {
    entries_.push_back({name, data, crc32(data.data(), data.size())});
}

std::string Writer::bytes() const {
    uint16_t date = 0, time = 0;
    dos_now(date, time);
    constexpr uint16_t kUtf8Names = 1u << 11;
    std::string out, central;
    for (const auto& e : entries_) {
        const auto offset = (uint32_t)out.size();
        // local file header
        put32(out, 0x04034b50);
        put16(out, 20);  // version needed: 2.0
        put16(out, kUtf8Names);
        put16(out, 0);  // stored
        put16(out, time);
        put16(out, date);
        put32(out, e.crc);
        put32(out, (uint32_t)e.data.size());
        put32(out, (uint32_t)e.data.size());
        put16(out, (uint16_t)e.name.size());
        put16(out, 0);
        out += e.name;
        out += e.data;
        // central directory entry
        put32(central, 0x02014b50);
        put16(central, 20);  // made by: 2.0, MS-DOS attributes
        put16(central, 20);
        put16(central, kUtf8Names);
        put16(central, 0);
        put16(central, time);
        put16(central, date);
        put32(central, e.crc);
        put32(central, (uint32_t)e.data.size());
        put32(central, (uint32_t)e.data.size());
        put16(central, (uint16_t)e.name.size());
        put16(central, 0);  // extra
        put16(central, 0);  // comment
        put16(central, 0);  // disk
        put16(central, 0);  // internal attributes
        put32(central, 0);  // external attributes
        put32(central, offset);
        central += e.name;
    }
    const auto cd_offset = (uint32_t)out.size();
    out += central;
    put32(out, 0x06054b50);
    put16(out, 0);
    put16(out, 0);
    put16(out, (uint16_t)entries_.size());
    put16(out, (uint16_t)entries_.size());
    put32(out, (uint32_t)central.size());
    put32(out, cd_offset);
    put16(out, 0);
    return out;
}

bool Writer::save(const std::filesystem::path& path, std::string& err) const {
    std::error_code ec;
    if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path(), ec);
    auto tmp = path;
    tmp += ".part";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            err = "cannot create the file";
            return false;
        }
        const std::string b = bytes();
        f.write(b.data(), (std::streamsize)b.size());
        if (!f) {
            err = "cannot write the file (is the disk full?)";
            f.close();
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        err = ec.message();
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

}  // namespace zipw
