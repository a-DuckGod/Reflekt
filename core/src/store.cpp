#include "store.h"

#include "scene.h"
#include "util.h"

#include <reflekt/product_config.h>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <thread>
#endif

#include <atomic>
#include <chrono>
#include <format>
#include <fstream>
#include <regex>
#include <sstream>

namespace rk {

std::filesystem::path default_store_dir() {
#ifdef _WIN32
    PWSTR p = nullptr;
    std::filesystem::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) out = std::filesystem::path(p) / REFLEKT_STORE_DIR_NAME;
    CoTaskMemFree(p);
    return out;
#else
    if (const char* x = getenv("XDG_DATA_HOME"); x && *x) return std::filesystem::path(x) / REFLEKT_STORE_DIR_NAME;
    if (const char* h = getenv("HOME"); h && *h) return std::filesystem::path(h) / ".local" / "share" / REFLEKT_STORE_DIR_NAME;
    return {};
#endif
}

std::filesystem::path scene_path(const std::filesystem::path& store, const std::string& id) {
    return store / "scenes" / (widen(id) + L".json");
}

bool is_scene_id(const std::string& id) {
    static const std::regex id_re("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$");
    return std::regex_match(id, id_re);
}

namespace {

// Serialises save_scene's read-check-write and sync_library across threads and apps (the
// editor, Transcode and Premiere share one store). The lock file is opened without sharing,
// so a second opener waits until the first closes it; Windows closes it if the app dies.
#ifdef _WIN32
class StoreLock {
public:
    explicit StoreLock(const std::filesystem::path& store) {
        std::error_code ec;
        std::filesystem::create_directories(store, ec);
        const auto path = store / L"store.lock";
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while ((h_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN, nullptr)) ==
               INVALID_HANDLE_VALUE) {
            if (GetLastError() != ERROR_SHARING_VIOLATION || std::chrono::steady_clock::now() > deadline) break;
            Sleep(10);
        }
    }
    ~StoreLock() {
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
    }
    StoreLock(const StoreLock&) = delete;
    StoreLock& operator=(const StoreLock&) = delete;
    bool held() const { return h_ != INVALID_HANDLE_VALUE; }

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
};
#else
// POSIX: flock on a separate open of the file, which also excludes other threads of this
// process (each holds its own open file description).
class StoreLock {
public:
    explicit StoreLock(const std::filesystem::path& store) {
        std::error_code ec;
        std::filesystem::create_directories(store, ec);
        const auto path = store / "store.lock";
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        fd_ = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (fd_ < 0) return;
        while (flock(fd_, LOCK_EX | LOCK_NB) != 0) {
            if (std::chrono::steady_clock::now() > deadline) {
                close(fd_);
                fd_ = -1;
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    ~StoreLock() {
        if (fd_ >= 0) close(fd_);  // releases the lock
    }
    StoreLock(const StoreLock&) = delete;
    StoreLock& operator=(const StoreLock&) = delete;
    bool held() const { return fd_ >= 0; }

private:
    int fd_ = -1;
};
#endif

constexpr const char* kStoreBusy = "the scene store is busy (another Reflekt app is saving); try again";

}  // namespace

std::optional<std::string> read_text_file(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

bool write_file_atomic(const std::filesystem::path& p, const std::string& data, std::string& err) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    // One temp file per call: with only the process id, two threads saving the same file
    // (or two scenes' shared files) collided and one save failed.
    static std::atomic<unsigned> counter{0};
    auto tmp = p;
#ifndef _WIN32
    tmp += ".tmp-" + std::to_string(getpid()) + "-" + std::to_string(++counter);
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) {
        err = "cannot create " + tmp.string();
        return false;
    }
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size() && fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok = fclose(f) == 0 && ok;
    if (ok) {
        std::filesystem::rename(tmp, p, ec);  // replaces p atomically
        ok = !ec;
    }
    if (!ok) {
        std::filesystem::remove(tmp, ec);
        err = "cannot write " + p.string();
        return false;
    }
    return true;
#else
    tmp += L".tmp-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++counter);
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = "cannot create " + narrow(tmp.wstring());
        return false;
    }
    DWORD written = 0;
    BOOL ok = WriteFile(h, data.data(), (DWORD)data.size(), &written, nullptr) && written == data.size() && FlushFileBuffers(h);
    DWORD error = ok ? 0 : GetLastError();
    CloseHandle(h);
    if (ok && !MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        ok = FALSE;
        error = GetLastError();
    }
    if (!ok) {
        DeleteFileW(tmp.c_str());  // before this, GetLastError() was the write's or the move's error
        err = "cannot write " + narrow(p.wstring()) + " (error " + std::to_string(error) + ")";
        return false;
    }
    return true;
#endif
}

namespace {

// save_scene without taking the store lock (the caller holds it).
bool save_scene_locked(const std::filesystem::path& store, const std::string& utf8_json, long long expected_revision,
                       long long& out_revision, std::string& err) {
    std::string perr;
    auto s = parse_scene(utf8_json, perr);
    if (!s) {
        err = perr;
        return false;
    }
    if (s->readOnly) {
        err = "scene was written by a newer Reflekt; refusing to overwrite it";
        return false;
    }
    if (!is_scene_id(s->id)) {
        err = "scene id must be a lowercase UUID";
        return false;
    }
    auto path = scene_path(store, s->id);
    long long stored_rev = 0;
    const auto old = read_text_file(path);
    if (old) {
        const auto oj = json::parse(*old, nullptr, false);
        if (oj.is_object() && oj.contains("schemaVersion") && oj["schemaVersion"].is_number_integer() &&
            oj["schemaVersion"] > current_schema_version()) {
            err = "scene on disk was written by a newer Reflekt; refusing to overwrite it";
            return false;
        }
        stored_rev = whole_or(oj, "revision", 0);
    }
    if (expected_revision > 0 && stored_rev != expected_revision) {
        err = std::format("scene changed on disk (revision {} vs expected {})", stored_rev, expected_revision);
        return false;
    }
    const long long base = std::max(stored_rev, s->revision);
    if (stored_rev > 0 && base == INT64_MAX) {
        err = "scene revision is too large to increment";
        return false;
    }
    if (old) {
        auto hist = store / "history" / widen(s->id) / (std::to_wstring(stored_rev) + L".json");
        std::string herr;
        write_file_atomic(hist, *old, herr);
    }
    json doc = s->doc;
    out_revision = base + (stored_rev > 0 ? 1 : 0);
    if (out_revision < 1) out_revision = 1;
    doc["revision"] = out_revision;
    doc["modifiedAt"] = std::format("{:%FT%TZ}", std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
    doc["createdWith"] = std::string(REFLEKT_PRODUCT_NAME " ") + REFLEKT_VERSION;
    return write_file_atomic(path, doc.dump(2), err);
}

}  // namespace

bool save_scene(const std::filesystem::path& store, const std::string& utf8_json, long long expected_revision,
                long long& out_revision, std::string& err) {
    StoreLock lock(store);
    if (!lock.held()) {
        err = kStoreBusy;
        return false;
    }
    return save_scene_locked(store, utf8_json, expected_revision, out_revision, err);
}

int sync_library(const std::filesystem::path& store, const std::filesystem::path& library_dir, std::string& err) {
    StoreLock lock(store);
    if (!lock.held()) {
        err = kStoreBusy;
        return 0;
    }
    auto record_path = store / "library-offered.json";
    json record = json::object();
    if (auto txt = read_text_file(record_path)) {
        try { record = json::parse(*txt); } catch (...) { record = json::object(); }
    }
    if (!record.contains("offered") || !record["offered"].is_array()) record["offered"] = json::array();
    auto offered = [&](const std::string& id) {
        for (auto& x : record["offered"]) if (x == id) return true;
        return false;
    };
    int added = 0;
    bool changed = false;
    std::error_code ec;
    for (auto& e : std::filesystem::directory_iterator(library_dir, ec)) {
        if (e.path().extension() != L".json") continue;
        auto txt = read_text_file(e.path());
        if (!txt) continue;
        json j;
        try { j = json::parse(*txt); } catch (...) { continue; }
        std::string id = j.value("id", "");
        if (id.empty() || offered(id)) continue;
        if (!std::filesystem::exists(scene_path(store, id), ec)) {
            j["origin"] = {{"libraryId", id}, {"libraryRevision", whole_or(j, "revision", 1)}};
            long long rev = 0;
            std::string serr;
            if (!save_scene_locked(store, j.dump(), 0, rev, serr)) {
                err += narrow(e.path().filename().wstring()) + ": " + serr + "\n";
                continue;
            }
            ++added;
        }
        record["offered"].push_back(id);
        changed = true;
    }
    if (changed) {
        std::string werr;
        write_file_atomic(record_path, record.dump(2), werr);
    }
    return added;
}

std::string list_scenes_json(const std::filesystem::path& store) {
    json arr = json::array();
    std::error_code ec;
    for (auto& e : std::filesystem::directory_iterator(store / "scenes", ec)) {
        if (e.path().extension() != L".json") continue;
        auto txt = read_text_file(e.path());
        if (!txt) continue;
        try {
            auto j = json::parse(*txt);
            arr.push_back({{"id", j.value("id", "")}, {"name", j.value("name", "")}, {"revision", whole_or(j, "revision", 0)},
                           {"modifiedAt", j.value("modifiedAt", "")}, {"path", narrow(e.path().wstring())}});
        } catch (...) {
        }
    }
    return arr.dump();
}

}  // namespace rk
