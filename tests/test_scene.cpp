// Scene parsing, migration and graph resolution (no FFmpeg involved).
#include "helpers.h"
#include "scene.h"
#include "store.h"

#include <doctest/doctest.h>

#include <limits>

using namespace th;

namespace {
rk::Scene parse_ok(const json& j) {
    std::string err;
    auto s = rk::parse_scene(j.dump(), err);
    REQUIRE_MESSAGE(s.has_value(), err);
    return *s;
}
std::string parse_err(const std::string& text) {
    std::string err;
    auto s = rk::parse_scene(text, err);
    CHECK_FALSE(s.has_value());
    return err;
}
bool has(const std::vector<rk::Finding>& f, const std::string& code) {
    for (auto& x : f) if (x.code == code) return true;
    return false;
}
}  // namespace

TEST_CASE("library preset parses and resolves into two chains and one muxer") {
    auto txt = rk::read_text_file(std::filesystem::path(REFLEKT_SOURCE_DIR) / "library" / "youtube-1080p60-nvenc-hevc.json");
    REQUIRE(txt);
    std::string err;
    auto s = rk::parse_scene(*txt, err);
    REQUIRE(s);
    CHECK(s->name == "YouTube 1080p60 · HEVC (SDR)");
    auto g = rk::resolve_graph(*s);
    CHECK_FALSE(rk::has_errors(g.findings));
    REQUIRE(g.chains.size() == 2);
    REQUIRE(g.muxers.size() == 1);
    REQUIRE(g.muxers[0].inputs.size() == 2);
    CHECK(g.chains[g.muxers[0].inputs[0].chain].encoder->id == "venc");  // pin order in0, in1
    CHECK(g.chains[g.muxers[0].inputs[1].chain].encoder->id == "aenc");
}

TEST_CASE("malformed scenes are rejected with a reason") {
    CHECK(parse_err("{not json").find("invalid JSON") != std::string::npos);
    CHECK(parse_err(R"({"id":"x","name":"n","nodes":[],"links":[]})").find("schemaVersion") != std::string::npos);
    auto j = scene();
    node(j, "a", "encoderx", json::object());
    CHECK(parse_err(j.dump()).find("unknown type") != std::string::npos);
    auto d = scene();
    node(d, "a", "input.video", json::object());
    node(d, "a", "input.audio", {{"tracks", "mix"}});
    CHECK(parse_err(d.dump()).find("duplicate") != std::string::npos);
}

TEST_CASE("a scene from a newer schema opens read-only instead of failing") {
    auto j = scene();
    j["schemaVersion"] = 99;
    node(j, "x", "some.future.node", json::object());
    auto s = parse_ok(j);
    CHECK(s.readOnly);
    CHECK(s.schemaVersion == 99);
}

TEST_CASE("migration refuses versions below 1") {
    rk::json d = {{"schemaVersion", 0}};
    std::string err;
    CHECK_FALSE(rk::migrate(d, err));
    auto huge = scene();
    huge["schemaVersion"] = 4294967297ULL;  // would wrap to schema 1
    CHECK_FALSE(rk::migrate(huge, err));
    CHECK(parse_err(huge.dump()).find("schemaVersion") != std::string::npos);
    rk::json ok = {{"schemaVersion", 1}};
    CHECK(rk::migrate(ok, err));
}

TEST_CASE("unconnected inputs are ignored, never turned into empty streams") {
    auto j = simple_scene("libx264", json::object(), "matroska", "aac");
    node(j, "spare", "input.audio", {{"tracks", json::array({3})}});
    auto g = rk::resolve_graph(parse_ok(j));
    CHECK(has(g.findings, "I_INPUT_IGNORED"));
    CHECK(g.chains.size() == 2);
    CHECK(g.muxers[0].inputs.size() == 2);
}

TEST_CASE("disabled nodes drop their path") {
    auto j = simple_scene("libx264", json::object(), "matroska", "aac");
    for (auto& n : j["nodes"]) if (n["id"] == "aenc") n["enabled"] = false;
    auto g = rk::resolve_graph(parse_ok(j));
    CHECK_FALSE(rk::has_errors(g.findings));
    CHECK(g.muxers[0].inputs.size() == 1);
}

TEST_CASE("structural errors are reported per node") {
    SUBCASE("audio input feeding a video encoder") {
        auto j = simple_scene("libx264", json::object(), "matroska");
        node(j, "ain", "input.audio", {{"tracks", "mix"}});
        j["links"][0]["from"]["node"] = "ain";
        CHECK(has(rk::resolve_graph(parse_ok(j)).findings, "E_MEDIA_MISMATCH"));
    }
    SUBCASE("two links into one pin") {
        auto j = simple_scene("libx264", json::object(), "matroska");
        node(j, "vin2", "input.video", json::object());
        link(j, "vin2", "venc");
        CHECK(has(rk::resolve_graph(parse_ok(j)).findings, "E_PIN_MULTIPLE"));
    }
    SUBCASE("two spellings of the same muxer pin") {
        auto j = simple_scene("libx264", json::object(), "matroska", "aac");
        j["links"].back()["to"]["pin"] = "in00";
        CHECK(has(rk::resolve_graph(parse_ok(j)).findings, "E_PIN_MULTIPLE"));
    }
    SUBCASE("filter loop") {
        auto j = scene();
        node(j, "f1", "filter", {{"filter", "null"}, {"media", "video"}});
        node(j, "f2", "filter", {{"filter", "null"}, {"media", "video"}});
        node(j, "enc", "encoder", {{"encoder", "libx264"}, {"media", "video"}});
        node(j, "mux", "muxer", {{"format", "matroska"}});
        node(j, "out", "output.file", json::object());
        link(j, "f1", "f2");
        link(j, "f2", "f1");
        link(j, "f2", "enc");
        link(j, "enc", "mux", "in0");
        link(j, "mux", "out");
        auto f = rk::resolve_graph(parse_ok(j)).findings;
        CHECK((has(f, "E_CYCLE") || has(f, "E_PIN_MULTIPLE")));
    }
    SUBCASE("no output at all") {
        auto j = scene();
        node(j, "vin", "input.video", json::object());
        CHECK(has(rk::resolve_graph(parse_ok(j)).findings, "E_NO_OUTPUTS"));
    }
}

TEST_CASE("one encoder fans out to two muxers without duplicating the chain") {
    auto j = simple_scene("libx264", json::object(), "matroska");
    node(j, "mux2", "muxer", {{"format", "mp4"}});
    node(j, "out2", "output.file", {{"filename", "{host_dir}/{host_name}-copy.mp4"}});
    link(j, "venc", "mux2", "in0");
    link(j, "mux2", "out2");
    auto g = rk::resolve_graph(parse_ok(j));
    CHECK_FALSE(rk::has_errors(g.findings));
    CHECK(g.chains.size() == 1);
    CHECK(g.muxers.size() == 2);
}

TEST_CASE("overrides downgrade only overridable errors") {
    std::vector<rk::Finding> f = {{rk::Severity::Error, "mux", "E_CODEC_CONTAINER", "x", true},
                                  {rk::Severity::Error, "mux", "E_OTHER", "y", false}};
    auto j = scene();
    j["validationOverrides"] = json::array({{{"code", "E_CODEC_CONTAINER"}, {"nodeId", "mux"}}, {{"code", "E_OTHER"}, {"nodeId", "mux"}}});
    rk::apply_overrides(parse_ok(j), f);
    CHECK(f[0].severity == rk::Severity::Warning);
    CHECK(f[0].overridden);
    CHECK(f[1].severity == rk::Severity::Error);
}

TEST_CASE("whole numbers: a float that is too big or not whole falls back instead of wrapping") {
    // The scene fuzzer found "revision": 1.88889e+102, which used to be read straight into an
    // integer (undefined behaviour). Only integers, and floats that are whole and fit, count.
    CHECK(rk::whole_or(json(7), 1) == 7);
    CHECK(rk::whole_or(json(7.0), 1) == 7);
    CHECK(rk::whole_or(json(std::numeric_limits<uint64_t>::max()), 1) == 1);
    CHECK(rk::whole_or(json(-3.0), 1) == -3);
    CHECK(rk::whole_or(json(7.5), 1) == 1);
    CHECK(rk::whole_or(json(1.88889e102), 1) == 1);
    CHECK(rk::whole_or(json(-1e300), 1) == 1);
    CHECK(rk::whole_or(json(std::numeric_limits<double>::quiet_NaN()), 1) == 1);
    CHECK(rk::whole_or(json("7"), 1) == 1);
    CHECK(rk::int_or(json(3e9), 5) == 5);
    CHECK(rk::int_or(json(4096.0), 5) == 4096);
    CHECK(rk::int_or(json::object({{"g", 120}}), "g", 5) == 120);
    CHECK(rk::int_or(json::object(), "g", 5) == 5);

    auto txt = rk::read_text_file(std::filesystem::path(REFLEKT_SOURCE_DIR) / "library" / "youtube-1080p60-nvenc-hevc.json");
    REQUIRE(txt);
    json j = json::parse(*txt);
    j["revision"] = 1.88889e102;
    CHECK(parse_ok(j).revision == 1);
    j["revision"] = 12.0;
    CHECK(parse_ok(j).revision == 12);
}
