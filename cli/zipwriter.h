// A small ZIP writer for the self-test's report: files are stored (not compressed), names are
// UTF-8. Enough for a few megabytes of text and logs; no ZIP64, so under 4 GB in all.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace zipw {

uint32_t crc32(const void* data, size_t size, uint32_t crc = 0);

class Writer {
public:
    // Adds a file under `name` (forward slashes for folders, UTF-8).
    void add(const std::string& name, const std::string& data);
    // The whole archive in memory.
    std::string bytes() const;
    // Writes it to `path` (through a temporary file next to it, renamed at the end).
    bool save(const std::filesystem::path& path, std::string& err) const;
    size_t count() const { return entries_.size(); }

private:
    struct Entry {
        std::string name, data;
        uint32_t crc = 0;
    };
    std::vector<Entry> entries_;
};

}  // namespace zipw
