#include "trust.h"

#include "scene.h"
#include "store.h"

#include <chrono>
#include <format>

namespace rk {

namespace {

std::filesystem::path trust_file(const std::filesystem::path& store) { return store / "trusted-destinations.json"; }

json load_trust(const std::filesystem::path& store) {
    if (auto txt = read_text_file(trust_file(store))) {
        try {
            json j = json::parse(*txt);
            if (j.is_object() && j.contains("destinations") && j["destinations"].is_array()) return j;
        } catch (...) {
        }
    }
    return json{{"destinations", json::array()}};
}

bool same(const json& e, const std::string& kind, const std::string& value) {
    return e.is_object() && e.value("kind", "") == kind && e.value("value", "") == value;
}

// A path step that leads out of its folder: "..", and the spellings Windows reads the same
// way because it drops trailing dots and spaces ("...", ".. ").
bool is_up_step(std::string part) {
    size_t dots = 0;
    for (char c : part) dots += c == '.';
    while (!part.empty() && (part.back() == '.' || part.back() == ' ')) part.pop_back();
    return part.empty() && dots >= 2;
}

}  // namespace

bool is_destination_kind(const std::string& kind) { return kind == "file" || kind == "network" || kind == "attachment"; }

bool destination_needs_approval(const std::string& kind, const std::string& value) {
    if (kind != "file") return true;
    const std::string p = value.empty() ? "{host_path}" : value;
    std::string rest;
    if (p.starts_with("{host_path}")) rest = p.substr(11);
    else if (p.starts_with("{host_dir}") && (p.size() == 10 || p[10] == '/' || p[10] == '\\')) rest = p.substr(10);
    else return true;
    size_t start = 0;
    while (true) {
        size_t end = rest.find_first_of("/\\", start);
        if (is_up_step(rest.substr(start, end == std::string::npos ? std::string::npos : end - start))) return true;
        if (end == std::string::npos) return false;
        start = end + 1;
    }
}

bool is_destination_trusted(const std::filesystem::path& store, const std::string& kind, const std::string& value) {
    if (!destination_needs_approval(kind, value)) return true;
    const json trust = load_trust(store);  // keep alive: a range-for over a temporary's member would dangle
    for (auto& e : trust["destinations"])
        if (same(e, kind, value)) return true;
    return false;
}

bool set_destination_trusted(const std::filesystem::path& store, const std::string& kind, const std::string& value, bool trusted,
                             std::string& err) {
    if (!is_destination_kind(kind)) {
        err = "unknown destination kind '" + kind + "' (file, network or attachment)";
        return false;
    }
    if (trusted && !destination_needs_approval(kind, value)) return true;  // nothing to record
    json j = load_trust(store);
    auto& arr = j["destinations"];
    for (auto it = arr.begin(); it != arr.end();) {
        if (same(*it, kind, value)) it = arr.erase(it);
        else ++it;
    }
    if (trusted)
        arr.push_back({{"kind", kind},
                       {"value", value},
                       {"approvedAt", std::format("{:%FT%TZ}", std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()))}});
    return write_file_atomic(trust_file(store), j.dump(2), err);
}

}  // namespace rk
