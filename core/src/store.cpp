#include "store.h"

#include "scene.h"
#include "util.h"

#include <reflekt/product_config.h>

#include <windows.h>
#include <shlobj.h>

#include <chrono>
#include <format>
#include <fstream>
#include <regex>
#include <sstream>

namespace rk {

std::filesystem::path default_store_dir() {
    PWSTR p = nullptr;
    std::filesystem::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) out = std::filesystem::path(p) / REFLEKT_STORE_DIR_NAME;
    CoTaskMemFree(p);
    return out;
}

std::filesystem::path scene_path(const std::filesystem::path& store, const std::string& id) {
    return store / "scenes" / (widen(id) + L".json");
}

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
    auto tmp = p;
    tmp += L".tmp-" + std::to_wstring(GetCurrentProcessId());
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = "cannot create " + narrow(tmp.wstring());
        return false;
    }
    DWORD written = 0;
    BOOL ok = WriteFile(h, data.data(), (DWORD)data.size(), &written, nullptr) && written == data.size() && FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok || !MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        err = "cannot write " + narrow(p.wstring()) + " (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    return true;
}

bool save_scene(const std::filesystem::path& store, const std::string& utf8_json, long long expected_revision,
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
    static const std::regex id_re("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$");
    if (!std::regex_match(s->id, id_re)) {
        err = "scene id must be a lowercase UUID";
        return false;
    }
    auto path = scene_path(store, s->id);
    long long stored_rev = 0;
    if (auto old = read_text_file(path)) {
        try {
            auto oj = json::parse(*old);
            stored_rev = oj.value("revision", 0LL);
            auto hist = store / "history" / widen(s->id) / (std::to_wstring(stored_rev) + L".json");
            std::string herr;
            write_file_atomic(hist, *old, herr);
        } catch (...) {
        }
    }
    if (expected_revision > 0 && stored_rev != expected_revision) {
        err = std::format("scene changed on disk (revision {} vs expected {})", stored_rev, expected_revision);
        return false;
    }
    json doc = s->doc;
    out_revision = std::max(stored_rev, s->revision) + (stored_rev > 0 ? 1 : 0);
    if (out_revision < 1) out_revision = 1;
    doc["revision"] = out_revision;
    doc["modifiedAt"] = std::format("{:%FT%TZ}", std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
    doc["createdWith"] = std::string(REFLEKT_PRODUCT_NAME " ") + REFLEKT_VERSION;
    return write_file_atomic(path, doc.dump(2), err);
}

int sync_library(const std::filesystem::path& store, const std::filesystem::path& library_dir, std::string& err) {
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
            j["origin"] = {{"libraryId", id}, {"libraryRevision", j.value("revision", 1LL)}};
            long long rev = 0;
            std::string serr;
            if (!save_scene(store, j.dump(), 0, rev, serr)) {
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
            arr.push_back({{"id", j.value("id", "")}, {"name", j.value("name", "")}, {"revision", j.value("revision", 0LL)},
                           {"modifiedAt", j.value("modifiedAt", "")}, {"path", narrow(e.path().wstring())}});
        } catch (...) {
        }
    }
    return arr.dump();
}

}  // namespace rk
