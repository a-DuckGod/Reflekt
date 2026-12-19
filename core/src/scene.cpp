#include "scene.h"

#include <reflekt/product_config.h>

#include <algorithm>
#include <functional>
#include <regex>
#include <set>

namespace rk {

// ---------------------------------------------------------------- findings

json findings_to_json(const std::vector<Finding>& f) {
    json arr = json::array();
    for (auto& x : f) {
        arr.push_back({{"severity", x.severity == Severity::Error ? "error" : x.severity == Severity::Warning ? "warning" : "info"},
                       {"nodeId", x.nodeId},
                       {"code", x.code},
                       {"message", x.message},
                       {"overridable", x.overridable},
                       {"overridden", x.overridden}});
        if (!x.replacement.empty()) arr.back()["replacement"] = x.replacement;
    }
    return arr;
}

bool has_errors(const std::vector<Finding>& f) {
    return std::any_of(f.begin(), f.end(), [](const Finding& x) { return x.severity == Severity::Error; });
}

void apply_overrides(const Scene& s, std::vector<Finding>& f) {
    for (auto& x : f) {
        if (!x.overridable || x.severity != Severity::Error) continue;
        for (auto& [code, node] : s.overrides) {
            if (code == x.code && node == x.nodeId) {
                x.severity = Severity::Warning;
                x.overridden = true;
                x.message += " (allowed by override)";
            }
        }
    }
}

// ---------------------------------------------------------------- nodes

NodeType node_type_from_string(const std::string& s) {
    static const std::map<std::string, NodeType> m = {
        {"input.video", NodeType::InputVideo}, {"input.audio", NodeType::InputAudio},
        {"filter", NodeType::Filter},          {"encoder", NodeType::Encoder},
        {"muxer", NodeType::Muxer},            {"output.file", NodeType::OutputFile},
        {"output.network", NodeType::OutputNetwork}, {"postprocess", NodeType::PostProcess}};
    auto it = m.find(s);
    return it == m.end() ? NodeType::Unknown : it->second;
}

Media Node::media() const {
    if (type == NodeType::InputVideo) return Media::Video;
    if (type == NodeType::InputAudio) return Media::Audio;
    if (type == NodeType::Filter || type == NodeType::Encoder) {
        auto m = str("media");
        return m == "video" ? Media::Video : m == "audio" ? Media::Audio : Media::None;
    }
    return Media::None;
}

std::string Node::str(const char* key, const std::string& def) const {
    auto it = data.find(key);
    if (it == data.end() || !it->is_string()) return def;
    return it->get<std::string>();
}

bool Node::flag(const char* key, bool def) const {
    auto it = data.find(key);
    return it != data.end() && it->is_boolean() ? it->get<bool>() : def;
}

bool network_realtime(const Node& n) {
    const std::string url = n.str("url");
    const bool http = url.starts_with("http://") || url.starts_with("https://");
    return n.flag("realtime", !http);
}

double size_target_mb(const Node& n) {
    auto g = n.data.find("global");
    if (g == n.data.end() || !g->is_object()) return 0;
    auto t = g->find("targetSizeMB");
    return t != g->end() && t->is_number() && t->get<double>() > 0 ? t->get<double>() : 0;
}

namespace {
double option_number(const Node& n, const char* key) {
    auto o = n.data.find("options");
    if (o == n.data.end() || !o->is_object()) return 0;
    auto v = o->find(key);
    if (v == o->end()) return 0;
    // dict_from sends only string-valued options to FFmpeg.
    if (!v->is_string()) return 0;
    try { return std::stod(v->get<std::string>()); } catch (...) { return 0; }
}
bool has_option(const Node& n, const char* key) {
    auto o = n.data.find("options");
    return o != n.data.end() && o->is_object() && o->contains(key) && (*o)[key].is_string();
}
}  // namespace

bool size_target_keeps_quality(const Node& n) {
    const std::string enc = n.str("encoder");
    auto o = n.data.find("options");
    const std::string rc = o != n.data.end() && o->is_object() && o->contains("rc") && (*o)["rc"].is_string() ? (*o)["rc"].get<std::string>() : "";
    if (enc.ends_with("_nvenc"))
        return option_number(n, "cq") > 0 && (rc.empty() || rc == "vbr") && !has_option(n, "qp");
    if (enc == "libx264" || enc == "libx265" || enc == "libsvtav1") return option_number(n, "crf") > 0 && !has_option(n, "qp");
    return false;
}

const Node* Scene::find(const std::string& nid) const {
    for (auto& n : nodes)
        if (n.id == nid) return &n;
    return nullptr;
}

// ---------------------------------------------------------------- migration

int current_schema_version() { return REFLEKT_SCHEMA_VERSION; }

namespace {
// kMigrations[i] upgrades a document from version (i + 1) to (i + 2).
// Example for the future:  [](json& d, std::string&) { d["newField"] = ...; return true; }
const std::vector<std::function<bool(json&, std::string&)>> kMigrations = {};
}  // namespace

bool migrate(json& doc, std::string& err) {
    int v = int_or(doc, "schemaVersion", 0);
    if (v < 1) {
        err = "schemaVersion missing or < 1";
        return false;
    }
    while (v < current_schema_version()) {
        size_t idx = static_cast<size_t>(v - 1);
        if (idx >= kMigrations.size() || !kMigrations[idx](doc, err)) {
            if (err.empty()) err = "no migration from schemaVersion " + std::to_string(v);
            return false;
        }
        doc["schemaVersion"] = ++v;
    }
    return true;
}

// ---------------------------------------------------------------- parsing

namespace {
std::optional<Scene> parse_scene_unchecked(const std::string& utf8, std::string& err);
}

std::optional<Scene> parse_scene(const std::string& utf8, std::string& err) {
    // An optional field of the wrong type ("description": 5, "enabled": "yes") throws from
    // the JSON library; it is a broken scene, not an internal error.
    try {
        return parse_scene_unchecked(utf8, err);
    } catch (const json::exception& e) {
        err = std::string("invalid scene: ") + e.what();
        return std::nullopt;
    }
}

namespace {
std::optional<Scene> parse_scene_unchecked(const std::string& utf8, std::string& err) {
    json doc;
    try {
        doc = json::parse(utf8);
    } catch (const std::exception& e) {
        err = std::string("invalid JSON: ") + e.what();
        return std::nullopt;
    }
    if (!doc.is_object()) {
        err = "scene must be a JSON object";
        return std::nullopt;
    }
    if (!doc.contains("schemaVersion") || !doc["schemaVersion"].is_number_integer()) {
        err = "schemaVersion missing";
        return std::nullopt;
    }

    Scene s;
    const int v = int_or(doc["schemaVersion"], 0);
    if (v < 1) {
        err = "schemaVersion must be a positive integer within range.";
        return std::nullopt;
    }
    if (v > current_schema_version()) {
        s.readOnly = true;  // newer file: open best-effort, never write back or export
    } else if (!migrate(doc, err)) {
        return std::nullopt;
    }
    s.schemaVersion = doc["schemaVersion"].get<int>();

    auto req_str = [&](const char* k) -> bool {
        if (!doc.contains(k) || !doc[k].is_string() || doc[k].get<std::string>().empty()) {
            err = std::string("'") + k + "' must be a non-empty string";
            return false;
        }
        return true;
    };
    if (!req_str("id") || !req_str("name")) return std::nullopt;
    s.id = doc["id"];
    s.name = doc["name"];
    s.description = doc.value("description", "");
    s.revision = whole_or(doc, "revision", 1);

    if (!doc.contains("nodes") || !doc["nodes"].is_array() || !doc.contains("links") || !doc["links"].is_array()) {
        err = "'nodes' and 'links' must be arrays";
        return std::nullopt;
    }

    std::set<std::string> ids;
    for (auto& jn : doc["nodes"]) {
        Node n;
        if (!jn.is_object() || !jn.contains("id") || !jn["id"].is_string() || !jn.contains("type") || !jn["type"].is_string()) {
            err = "every node needs string 'id' and 'type'";
            return std::nullopt;
        }
        n.id = jn["id"];
        n.typeName = jn["type"];
        n.type = node_type_from_string(n.typeName);
        if (n.type == NodeType::Unknown && !s.readOnly) {
            err = "node '" + n.id + "': unknown type '" + n.typeName + "'";
            return std::nullopt;
        }
        if (!ids.insert(n.id).second) {
            err = "duplicate node id '" + n.id + "'";
            return std::nullopt;
        }
        n.label = jn.value("label", n.id);
        n.enabled = jn.value("enabled", true);
        if (jn.contains("data") && jn["data"].is_object()) n.data = jn["data"];
        s.nodes.push_back(std::move(n));
    }

    for (auto& jl : doc["links"]) {
        try {
            s.links.push_back({jl.at("from").at("node"), jl.at("from").at("pin"), jl.at("to").at("node"), jl.at("to").at("pin")});
        } catch (const std::exception&) {
            err = "every link needs from.node/from.pin/to.node/to.pin";
            return std::nullopt;
        }
    }

    if (doc.contains("validationOverrides") && doc["validationOverrides"].is_array()) {
        for (auto& o : doc["validationOverrides"])
            if (o.is_object() && o.contains("code") && o.contains("nodeId"))
                s.overrides.emplace_back(o["code"].get<std::string>(), o["nodeId"].get<std::string>());
    }
    s.doc = std::move(doc);
    return s;
}
}  // namespace

// ---------------------------------------------------------------- graph resolution

namespace {

bool is_output(NodeType t) { return t == NodeType::OutputFile || t == NodeType::OutputNetwork; }

int muxer_pin_index(const std::string& pin) {
    static const std::regex re("^in([0-9]{1,3})$");
    std::smatch m;
    if (!std::regex_match(pin, m, re)) return -1;
    return std::stoi(m[1]);
}

bool valid_out_pin(const Node& n, const std::string& pin) {
    switch (n.type) {
        case NodeType::InputVideo:
        case NodeType::InputAudio:
        case NodeType::Filter:
        case NodeType::Encoder:
        case NodeType::Muxer: return pin == "out";
        default: return false;
    }
}

bool valid_in_pin(const Node& n, const std::string& pin) {
    switch (n.type) {
        case NodeType::Filter:
        case NodeType::Encoder:
        case NodeType::OutputFile:
        case NodeType::OutputNetwork: return pin == "in";
        case NodeType::Muxer: return muxer_pin_index(pin) >= 0;
        default: return false;
    }
}

}  // namespace

ResolvedGraph resolve_graph(const Scene& s) {
    ResolvedGraph g;
    auto add = [&](Severity sev, const std::string& node, std::string code, std::string msg) {
        g.findings.push_back({sev, node, std::move(code), std::move(msg)});
    };

    // incoming[(node,pin)] = link
    std::map<std::pair<std::string, std::string>, const Link*> incoming;
    std::map<std::string, int> outgoing_count;
    for (auto& l : s.links) {
        const Node* a = s.find(l.fromNode);
        const Node* b = s.find(l.toNode);
        if (!a || !b) {
            add(Severity::Error, a ? l.toNode : l.fromNode, "E_LINK_UNKNOWN_NODE",
                "Link refers to a node that does not exist (" + l.fromNode + " -> " + l.toNode + ").");
            continue;
        }
        if (!valid_out_pin(*a, l.fromPin) || !valid_in_pin(*b, l.toPin)) {
            add(Severity::Error, b->id, "E_LINK_BAD_PIN",
                "Cannot connect " + a->label + " (" + l.fromPin + ") to " + b->label + " (" + l.toPin + ").");
            continue;
        }
        // Muxer pins are numbered: in0 and in00 name the same input.
        const auto pin = b->type == NodeType::Muxer ? "in" + std::to_string(muxer_pin_index(l.toPin)) : l.toPin;
        auto key = std::make_pair(l.toNode, pin);
        if (incoming.count(key)) {
            add(Severity::Error, b->id, "E_PIN_MULTIPLE", b->label + ": input '" + l.toPin + "' has more than one connection.");
            continue;
        }
        incoming[key] = &l;
        outgoing_count[l.fromNode]++;
    }

    std::map<std::string, size_t> chain_of_encoder;
    std::set<std::string> used;

    // Walk encoder -> filters -> input. Returns chain index or -1.
    auto resolve_encoder = [&](const Node& enc) -> int {
        if (auto it = chain_of_encoder.find(enc.id); it != chain_of_encoder.end()) return (int)it->second;
        Chain c;
        c.encoder = &enc;
        const Node* cur = &enc;
        std::set<std::string> seen{enc.id};
        Media want = enc.media();
        if (want == Media::None) {
            add(Severity::Error, enc.id, "E_MEDIA_MISSING", enc.label + ": 'media' must be video or audio.");
            return -1;
        }
        while (true) {
            auto it = incoming.find({cur->id, "in"});
            if (it == incoming.end()) {
                add(Severity::Error, cur->id, "E_NOT_CONNECTED", cur->label + " has no input connected.");
                return -1;
            }
            const Node* src = s.find(it->second->fromNode);
            if (!seen.insert(src->id).second) {
                add(Severity::Error, src->id, "E_CYCLE", "The graph contains a loop at " + src->label + ".");
                return -1;
            }
            if (!src->enabled) {
                add(Severity::Info, enc.id, "I_PATH_DISABLED", enc.label + " is skipped because " + src->label + " is disabled.");
                return -1;
            }
            if (src->media() != want) {
                add(Severity::Error, cur->id, "E_MEDIA_MISMATCH",
                    cur->label + " expects " + (want == Media::Video ? "video" : "audio") + " but " + src->label + " provides " +
                        (src->media() == Media::Video ? "video" : src->media() == Media::Audio ? "audio" : "no media") + ".");
                return -1;
            }
            if (src->type == NodeType::Filter) {
                c.filters.insert(c.filters.begin(), src);
                cur = src;
                continue;
            }
            if (src->type == NodeType::InputVideo || src->type == NodeType::InputAudio) {
                c.input = src;
                break;
            }
            add(Severity::Error, cur->id, "E_LINK_BAD_PIN", cur->label + " must be fed by an input or a filter.");
            return -1;
        }
        g.chains.push_back(c);
        size_t idx = g.chains.size() - 1;
        chain_of_encoder[enc.id] = idx;
        return (int)idx;
    };

    std::map<std::string, size_t> mux_index;
    for (auto& out : s.nodes) {
        if (!is_output(out.type)) continue;
        if (!out.enabled) continue;
        auto it = incoming.find({out.id, "in"});
        if (it == incoming.end()) {
            add(Severity::Warning, out.id, "W_OUTPUT_UNCONNECTED", out.label + " is not connected to a muxer and will be ignored.");
            continue;
        }
        const Node* mux = s.find(it->second->fromNode);
        if (mux->type != NodeType::Muxer) {
            add(Severity::Error, out.id, "E_LINK_BAD_PIN", out.label + " must be fed by a muxer.");
            continue;
        }
        if (!mux->enabled) {
            add(Severity::Info, out.id, "I_PATH_DISABLED", out.label + " is skipped because " + mux->label + " is disabled.");
            continue;
        }
        auto [mi, inserted] = mux_index.try_emplace(mux->id, g.muxers.size());
        if (inserted) {
            ResolvedMux rm;
            rm.muxer = mux;
            g.muxers.push_back(rm);
        }
        g.muxers[mi->second].outputs.push_back(&out);
        used.insert(out.id);
        used.insert(mux->id);
    }

    for (auto& rm : g.muxers) {
        std::set<size_t> chains_in_mux;
        for (auto& [key, link] : incoming) {
            if (key.first != rm.muxer->id) continue;
            int pin = muxer_pin_index(key.second);
            const Node* enc = s.find(link->fromNode);
            if (enc->type != NodeType::Encoder) {
                add(Severity::Error, rm.muxer->id, "E_LINK_BAD_PIN", rm.muxer->label + " inputs must come from encoders.");
                continue;
            }
            if (!enc->enabled) {
                add(Severity::Info, enc->id, "I_PATH_DISABLED", enc->label + " is disabled; no stream is created for it.");
                continue;
            }
            int ci = resolve_encoder(*enc);
            if (ci < 0) continue;
            if (!chains_in_mux.insert((size_t)ci).second) {
                add(Severity::Error, rm.muxer->id, "E_DUPLICATE_STREAM", enc->label + " is connected to " + rm.muxer->label + " twice.");
                continue;
            }
            rm.inputs.push_back({pin, (size_t)ci});
        }
        std::sort(rm.inputs.begin(), rm.inputs.end(), [](auto& a, auto& b) { return a.pin < b.pin; });
        if (rm.inputs.empty())
            add(Severity::Error, rm.muxer->id, "E_MUXER_NO_INPUTS", rm.muxer->label + " has no connected streams.");
    }

    for (auto& c : g.chains) {
        used.insert(c.encoder->id);
        used.insert(c.input->id);
        for (auto* f : c.filters) used.insert(f->id);
    }

    for (auto& n : s.nodes) {
        if (n.type == NodeType::PostProcess) {
            if (n.enabled) g.postprocess.push_back(&n);
            continue;
        }
        if (used.count(n.id) || is_output(n.type)) continue;
        if (n.type == NodeType::InputVideo || n.type == NodeType::InputAudio) {
            if (n.enabled)
                add(Severity::Info, n.id, "I_INPUT_IGNORED", n.label + " is not connected to any output and will be ignored (no empty track is created).");
        } else if (n.enabled) {
            add(Severity::Info, n.id, "I_NODE_UNUSED", n.label + " does not lead to any output and will be ignored.");
        }
    }

    if (g.muxers.empty() || std::all_of(g.muxers.begin(), g.muxers.end(), [](auto& m) { return m.inputs.empty(); }))
        add(Severity::Error, "", "E_NO_OUTPUTS", "The scene has no complete path from an input to an output.");
    return g;
}

}  // namespace rk
