// Scene model: parse + migrate JSON, resolve the node graph into executable
// chains (input -> filters -> encoder -> muxer -> outputs), and collect findings.
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace rk {

using json = nlohmann::ordered_json;

// A whole number from a scene, which a person or another program may have written: an integer
// as it is, a float only when it is whole and fits, anything else `fallback`. (Reading a float
// like 1e300 straight into an integer is undefined behaviour in C++.)
inline long long whole_or(const json& v, long long fallback) {
    if (v.is_number_unsigned() && v.get<uint64_t>() > INT64_MAX) return fallback;
    if (v.is_number_integer()) return v.get<long long>();
    if (v.is_number_float()) {
        const double d = v.get<double>();
        if (d >= -9.0e18 && d <= 9.0e18 && (double)(long long)d == d) return (long long)d;
    }
    return fallback;
}
// The same for an int; values that don't fit an int also give `fallback`.
inline int int_or(const json& v, int fallback) {
    const long long n = whole_or(v, fallback);
    return n >= INT32_MIN && n <= INT32_MAX ? (int)n : fallback;
}
// A key of an object, or `fallback` when it is missing.
inline long long whole_or(const json& obj, const char* key, long long fallback) {
    auto it = obj.is_object() ? obj.find(key) : obj.end();
    return obj.is_object() && it != obj.end() ? whole_or(*it, fallback) : fallback;
}
inline int int_or(const json& obj, const char* key, int fallback) {
    auto it = obj.is_object() ? obj.find(key) : obj.end();
    return obj.is_object() && it != obj.end() ? int_or(*it, fallback) : fallback;
}

enum class Severity { Error, Warning, Info };

struct Finding {
    Severity severity = Severity::Error;
    std::string nodeId;
    std::string code;
    std::string message;
    bool overridable = false;
    bool overridden = false;
    std::string replacement;  // I_ENCODER_FALLBACK: the encoder that runs instead
};

json findings_to_json(const std::vector<Finding>& f);
bool has_errors(const std::vector<Finding>& f);

enum class NodeType { InputVideo, InputAudio, Filter, Encoder, Muxer, OutputFile, OutputNetwork, PostProcess, Unknown };
NodeType node_type_from_string(const std::string& s);
enum class Media { Video, Audio, None };

struct Node {
    std::string id;
    std::string typeName;
    NodeType type = NodeType::Unknown;
    std::string label;
    bool enabled = true;
    json data = json::object();

    Media media() const;  // for inputs/filters/encoders
    std::string str(const char* key, const std::string& def = {}) const;
    bool flag(const char* key, bool def) const;  // def when missing or not true/false
};

// An encoder node's size limit in MB ("global": {"targetSizeMB": N}), or 0 when it has none.
double size_target_mb(const Node& encoder);
// Whether a size target keeps the encoder's constant quality on under its rate ceiling
// ("capped quality"): NVENC VBR with cq > 0, x264/x265/SVT-AV1 with crf > 0, and no constant QP.
// Otherwise the export encodes at a bitrate under the ceiling (export.cpp apply_target_size).
bool size_target_keeps_quality(const Node& encoder);

// Whether a network output sends at the video's own pace ("realtime"), as live servers
// expect. On unless the node turns it off; off by default only for http(s)://, which is
// as often an upload as a live stream.
bool network_realtime(const Node& output);

struct Link {
    std::string fromNode, fromPin, toNode, toPin;
};

struct Scene {
    int schemaVersion = 0;
    bool readOnly = false;  // written by a newer Reflekt
    std::string id, name, description;
    long long revision = 0;
    std::vector<Node> nodes;
    std::vector<Link> links;
    std::vector<std::pair<std::string, std::string>> overrides;  // (code, nodeId)
    json doc;  // full document after migration (unknown fields preserved)

    const Node* find(const std::string& id) const;
};

// Parses and migrates. On failure returns nullopt and sets err.
std::optional<Scene> parse_scene(const std::string& utf8, std::string& err);

// Migration chain: v(n) -> v(n+1). Exposed for tests.
int current_schema_version();
bool migrate(json& doc, std::string& err);

// ---- graph resolution ----
struct Chain {
    const Node* input = nullptr;
    std::vector<const Node*> filters;  // in order input -> encoder
    const Node* encoder = nullptr;
};

struct MuxInput {
    int pin = 0;
    size_t chain = 0;  // index into ResolvedGraph::chains
};

struct ResolvedMux {
    const Node* muxer = nullptr;
    std::vector<MuxInput> inputs;  // sorted by pin
    std::vector<const Node*> outputs;
};

struct ResolvedGraph {
    std::vector<Chain> chains;  // one per active encoder
    std::vector<ResolvedMux> muxers;
    std::vector<const Node*> postprocess;
    std::vector<Finding> findings;
};

// Structural resolution only (no FFmpeg needed).
ResolvedGraph resolve_graph(const Scene& s);

// Applies scene.validationOverrides to overridable findings.
void apply_overrides(const Scene& s, std::vector<Finding>& f);

}  // namespace rk
