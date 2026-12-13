// Scene model: parse + migrate JSON, resolve the node graph into executable
// chains (input -> filters -> encoder -> muxer -> outputs), and collect findings.
#pragma once

#include <nlohmann/json.hpp>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace rk {

using json = nlohmann::ordered_json;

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
