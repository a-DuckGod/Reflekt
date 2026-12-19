// The built-in presets (library/) and the encoder fallback that lets the hardware ones run on
// every PC (core/src/fallback.h). GitHub's runners have no GPU: FakeHardware stands in for
// NVIDIA, AMD and Intel machines, so these check what each would choose, not that it runs.
#include "helpers.h"

#include "context.h"
#include "fallback.h"

#include <doctest/doctest.h>

#include <set>

extern "C" {
#include <libavcodec/avcodec.h>
}

using namespace th;

namespace {

struct Checked {
    std::vector<json> findings;
    std::string summary, extension, scene_json;
    json hints;
};

Checked check(const json& sj) {
    Checked c;
    rk_scene* sc = nullptr;
    std::string text = sj.dump();
    REQUIRE(rk_scene_load_json(ctx(), text.c_str(), &sc) == RK_OK);
    json f = json::parse(rk_scene_validate_json(sc, nullptr, nullptr));
    c.findings.assign(f.begin(), f.end());
    c.summary = rk_scene_summary(sc);
    c.extension = rk_scene_primary_extension(sc);
    c.hints = json::parse(rk_scene_host_hints_json(sc));
    c.scene_json = rk_scene_to_json(sc);
    rk_scene_destroy(sc);
    return c;
}

std::string errors_of(const std::vector<json>& f) {
    std::string s;
    for (auto& x : f)
        if (x["severity"] == "error") s += x["code"].get<std::string>() + ": " + x["message"].get<std::string>() + "\n";
    return s;
}

json& encoder_node(json& scene, const std::string& id = "venc") {
    for (auto& n : scene["nodes"])
        if (n["id"] == id) return n;
    FAIL("no node " << id);
    static json none;
    return none;
}

// The same scene with each fallback applied, as an export would run it.
rk::Scene effective(const json& sj, std::vector<rk::EncoderSubstitution>* subs = nullptr) {
    std::string err;
    auto s = rk::parse_scene(sj.dump(), err);
    REQUIRE_MESSAGE(s, err);
    auto done = rk::apply_encoder_fallbacks(ctx(), *s);
    if (subs) *subs = done;
    return *s;
}

std::string encoder_after(const json& sj, const std::string& id = "venc") {
    auto s = effective(sj);
    const rk::Node* n = s.find(id);
    REQUIRE(n);
    return n->str("encoder");
}

int codec_id(const std::string& encoder) {
    const AVCodec* c = avcodec_find_encoder_by_name(encoder.c_str());
    return c ? (int)c->id : -1;
}

}  // namespace

TEST_CASE("library: every preset has a unique id, a name and the current schema") {
    std::set<std::string> ids, names;
    const auto files = library_files();
    CHECK(files.size() >= 20);
    for (const auto& f : files) {
        CAPTURE(f);
        json s = library_scene(f);
        CHECK(s["schemaVersion"] == 1);
        CHECK(ids.insert(s["id"].get<std::string>()).second);
        CHECK(names.insert(s["name"].get<std::string>()).second);
        CHECK_FALSE(s["description"].get<std::string>().empty());
    }
}

TEST_CASE("library: every preset validates on this PC, whatever graphics card it has") {
    for (const auto& f : library_files()) {
        CAPTURE(f);
        auto c = check(library_scene(f));
        CHECK_MESSAGE(errors_of(c.findings).empty(), errors_of(c.findings));
        CHECK(c.summary.find("incomplete") == std::string::npos);
    }
}

TEST_CASE("library: with no graphics card, every video preset runs on the processor with the same codec and container") {
    FakeHardware none;
    int swapped = 0;
    for (const auto& f : library_files()) {
        CAPTURE(f);
        json sj = library_scene(f);
        auto c = check(sj);
        CHECK_MESSAGE(errors_of(c.findings).empty(), errors_of(c.findings));
        std::vector<rk::EncoderSubstitution> subs;
        auto eff = effective(sj, &subs);
        for (auto& sub : subs) {
            ++swapped;
            CHECK(has_finding(c.findings, "I_ENCODER_FALLBACK", "info"));
            CHECK_FALSE(rk::is_hw_encoder_name(sub.to));  // the processor: no GPU is left
            CHECK(codec_id(sub.to) == codec_id(sub.from));  // H.264 stays H.264, and so on
            CHECK(c.summary.find(sub.to + " (instead of " + sub.from + ")") != std::string::npos);
        }
        // The file format never changes: every muxer is as the scene has it.
        for (auto& n : sj["nodes"])
            if (n["type"] == "muxer") CHECK(eff.find(n["id"].get<std::string>())->data == n["data"]);
        // The scene itself is left as it was; only the export swaps.
        CHECK(json::parse(c.scene_json)["nodes"] == sj["nodes"]);
    }
    CHECK(swapped >= 12);  // every NVENC preset
}

TEST_CASE("fallback: other vendors first, then the processor, for the same codec") {
    using V = std::vector<std::string>;
    CHECK(rk::fallback_candidates("hevc_nvenc") == V{"hevc_amf", "hevc_qsv", "libx265"});
    CHECK(rk::fallback_candidates("h264_amf") == V{"h264_nvenc", "h264_qsv", "libx264"});
    CHECK(rk::fallback_candidates("av1_qsv") == V{"av1_nvenc", "av1_amf", "libsvtav1"});
    CHECK(rk::fallback_candidates("h264_mf") == V{"h264_nvenc", "h264_amf", "h264_qsv", "libx264"});
    CHECK(rk::fallback_candidates("libx264").empty());   // software: nothing to stand in for
    CHECK(rk::fallback_candidates("prores_ks").empty());
    CHECK(rk::fallback_candidates("mjpeg_qsv").empty());  // only H.264, HEVC and AV1
    auto only = [](std::set<std::string> ok) { return [ok](const std::string& n) { return ok.count(n) > 0; }; };
    CHECK(rk::pick_fallback("hevc_nvenc", only({"hevc_qsv", "libx265"})) == "hevc_qsv");
    CHECK(rk::pick_fallback("av1_nvenc", only({"libsvtav1"})) == "libsvtav1");
    CHECK_FALSE(rk::pick_fallback("h264_nvenc", only({"libx265"})).has_value());
}

TEST_CASE("fallback: an NVENC preset on an AMD, an Intel and a GPU-less PC") {
    json sj = library_scene("youtube-1080p60-nvenc-hevc.json");

    SUBCASE("AMD") {
        FakeHardware amd({"h264_amf", "hevc_amf", "av1_amf"});
        auto c = check(sj);
        CHECK(errors_of(c.findings).empty());
        CHECK(has_finding(c.findings, "I_ENCODER_FALLBACK", "info"));
        for (auto& f : c.findings)
            if (f["code"] == "I_ENCODER_FALLBACK") {
                CHECK(f["nodeId"] == "venc");
                CHECK(f["replacement"] == "hevc_amf");  // what Studio's library shows
            }
        CHECK(c.summary.starts_with("hevc_amf (instead of hevc_nvenc) QP 20 10-bit"));
        auto s = effective(sj);
        const json& d = s.find("venc")->data;
        CHECK(d["pixelFormat"] == "p010le");
        CHECK(d["options"]["rc"] == "cqp");
        CHECK(d["options"]["qp_i"] == "18");  // CQ 19 on NVENC
        CHECK(d["options"]["qp_p"] == "20");
        CHECK(d["options"]["profile"] == "main10");
        CHECK(d["global"]["maxrate"] == "40M");
        CHECK(s.find("venc")->label == "hevc_amf");
        // 10-bit 4:2:0 still: Premiere can hand over P010 frames as before.
        CHECK(c.hints["video"]["chroma420deep"] == true);
    }
    SUBCASE("Intel") {
        FakeHardware intel({"h264_qsv", "hevc_qsv", "av1_qsv"});
        auto s = effective(sj);
        const json& d = s.find("venc")->data;
        CHECK(d["encoder"] == "hevc_qsv");
        CHECK(d["options"]["global_quality"] == "19");
        CHECK(d["options"]["preset"] == "slower");  // p6
        CHECK_FALSE(d["global"].contains("maxrate"));  // ICQ: a max rate would turn it into VBR
        CHECK(errors_of(check(sj).findings).empty());
    }
    SUBCASE("NVIDIA and AMD can't, Intel can: the order is NVIDIA, AMD, Intel, processor") {
        FakeHardware intel_only({"hevc_qsv"});
        CHECK(encoder_after(sj) == "hevc_qsv");
    }
    SUBCASE("no graphics card") {
        FakeHardware none;
        auto s = effective(sj);
        const json& d = s.find("venc")->data;
        CHECK(d["encoder"] == "libx265");
        CHECK(d["pixelFormat"] == "yuv420p10le");
        CHECK(d["options"]["crf"] == "21");
        CHECK(d["options"]["preset"] == "medium");
        CHECK_FALSE(d["options"].contains("profile"));
        CHECK(d["global"]["bf"] == 3);
    }
    SUBCASE("the preset's own card") {
        FakeHardware nvidia({"h264_nvenc", "hevc_nvenc", "av1_nvenc"});
        auto c = check(sj);
        CHECK_FALSE(has_finding(c.findings, "I_ENCODER_FALLBACK"));
        CHECK(c.summary.starts_with("hevc_nvenc CQ 19"));
    }
}

TEST_CASE("fallback: a node can opt out, and then the export is refused as before") {
    FakeHardware none;
    json sj = library_scene("youtube-1080p60-nvenc-hevc.json");
    encoder_node(sj)["data"]["hardwareFallback"] = false;
    auto c = check(sj);
    CHECK(has_finding(c.findings, "E_ENCODER_UNAVAILABLE", "error"));
    CHECK_FALSE(has_finding(c.findings, "I_ENCODER_FALLBACK"));
    CHECK(encoder_after(sj) == "hevc_nvenc");
    // A wrong type is ignored (the default, on), with a warning.
    encoder_node(sj)["data"]["hardwareFallback"] = "no";
    c = check(sj);
    CHECK(has_finding(c.findings, "W_FIELD_TYPE"));
    CHECK(has_finding(c.findings, "I_ENCODER_FALLBACK"));
}

TEST_CASE("fallback: rate control carries over (constant quality, bitrate, CBR, size limit)") {
    SUBCASE("Discord: an average bitrate") {
        json d = library_scene("discord-small-nvenc-h264.json");
        const json& data = encoder_node(d)["data"];
        auto amf = rk::translate_encoder_data(data, "h264_nvenc", "h264_amf");
        CHECK(amf["options"]["rc"] == "vbr_peak");
        CHECK(amf["global"]["bitrate"] == "1M");
        CHECK(amf["global"]["maxrate"] == "1100k");
        auto x264 = rk::translate_encoder_data(data, "h264_nvenc", "libx264");
        CHECK_FALSE(x264["options"].contains("crf"));
        CHECK_FALSE(x264["options"].contains("multipass"));  // NVENC's own setting is dropped
        CHECK(x264["global"]["bitrate"] == "1M");
        CHECK(x264["pixelFormat"] == "yuv420p");
        auto qsv = rk::translate_encoder_data(data, "h264_nvenc", "h264_qsv");
        CHECK(qsv["pixelFormat"] == "nv12");  // QSV takes no planar YUV
        CHECK(qsv["options"]["profile"] == "high");
    }
    SUBCASE("Twitch: CBR") {
        json t = library_scene("twitch-archive-nvenc-h264.json");
        const json& data = encoder_node(t)["data"];
        CHECK(rk::translate_encoder_data(data, "h264_nvenc", "h264_amf")["options"]["rc"] == "cbr");
        auto qsv = rk::translate_encoder_data(data, "h264_nvenc", "h264_qsv");
        CHECK(qsv["global"]["maxrate"] == qsv["global"]["bitrate"]);  // QSV's CBR
        auto back = rk::translate_encoder_data(rk::translate_encoder_data(data, "h264_nvenc", "h264_qsv"), "h264_qsv", "h264_nvenc");
        CHECK(back["options"]["rc"] == "cbr");
    }
    SUBCASE("a size limit stays a size limit") {
        json data = {{"encoder", "hevc_nvenc"}, {"media", "video"}, {"global", {{"targetSizeMB", 10}}}, {"options", {{"rc", "vbr"}, {"preset", "p5"}}}};
        auto x = rk::translate_encoder_data(data, "hevc_nvenc", "libx265");
        CHECK(x["global"]["targetSizeMB"] == 10);
        CHECK_FALSE(x["options"].contains("crf"));
        CHECK(rk::translate_encoder_data(data, "hevc_nvenc", "hevc_amf")["options"]["rc"] == "vbr_peak");
    }
    SUBCASE("constant quality under a size limit stays constant quality (the limit is a ceiling)") {
        json data = {{"encoder", "hevc_nvenc"}, {"media", "video"}, {"global", {{"targetSizeMB", 10}}}, {"options", {{"rc", "vbr"}, {"cq", "28"}, {"preset", "p7"}}}};
        auto x = rk::translate_encoder_data(data, "hevc_nvenc", "libx265");
        CHECK(x["global"]["targetSizeMB"] == 10);
        CHECK(x["options"]["crf"] == "30");
    }
    SUBCASE("a fixed QP with a size limit still becomes a bitrate encode on the processor") {
        json data = {{"global", {{"targetSizeMB", 10}}}, {"options", {{"rc", "constqp"}, {"qp", "18"}, {"cq", "23"}}}};
        auto x = rk::translate_encoder_data(data, "h264_nvenc", "libx264");
        CHECK(x["global"]["targetSizeMB"] == 10);
        CHECK_FALSE(x["options"].contains("crf"));
    }
    SUBCASE("AV1: each encoder's own quality scale") {
        json a = library_scene("youtube-1080p60-av1-gpu.json");
        const json& data = encoder_node(a)["data"];
        auto amf = rk::translate_encoder_data(data, "av1_nvenc", "av1_amf");
        CHECK(amf["options"]["qp_i"] == "100");  // AV1 AMF: 0-255
        CHECK(amf["options"]["qp_p"] == "108");
        CHECK_FALSE(amf["options"].contains("profile"));
        CHECK(rk::translate_encoder_data(data, "av1_nvenc", "av1_qsv")["options"]["global_quality"] == "21");
        auto svt = rk::translate_encoder_data(data, "av1_nvenc", "libsvtav1");
        CHECK(svt["options"]["crf"] == "26");
        CHECK(svt["global"]["maxrate"] == "12M");  // capped CRF
        CHECK_FALSE(svt["global"].contains("bf"));
        CHECK(svt["pixelFormat"] == "yuv420p10le");
        // And back from AMF's scale: the same CQ.
        CHECK(rk::translate_encoder_data(amf, "av1_amf", "av1_nvenc")["options"]["cq"] == "26");
    }
    SUBCASE("HDR side data and colours come along") {
        json h = library_scene("youtube-4k60-hdr10-nvenc-hevc.json");
        auto x = rk::translate_encoder_data(encoder_node(h)["data"], "hevc_nvenc", "libx265");
        CHECK(x["sideData"] == encoder_node(h)["data"]["sideData"]);
    }
}

TEST_CASE("fallback: a malformed pixel format still gives validation findings") {
    FakeHardware none;
    auto sj = simple_scene("h264_nvenc", {{"pixelFormat", 123}}, "mp4");
    auto f = findings(sj);
    CHECK(has_finding(f, "I_ENCODER_FALLBACK"));
    CHECK(has_finding(f, "W_FIELD_TYPE"));
}

TEST_CASE("fallback: an encoder that can't take the pixel format is passed over") {
    // 4:4:4 from NVENC: neither AMF nor Quick Sync takes yuv444p, x265 does.
    FakeHardware all_but_nvidia({"hevc_amf", "hevc_qsv"});
    auto sj = simple_scene("hevc_nvenc", {{"pixelFormat", "yuv444p"}, {"options", {{"preset", "p4"}, {"cq", "22"}}}}, "matroska");
    CHECK(encoder_after(sj) == "libx265");
}

TEST_CASE("library: AV1 presets in MP4") {
    for (const char* f : {"youtube-1080p60-av1-svt.json", "youtube-4k60-av1-svt.json", "youtube-1080p60-av1-gpu.json", "youtube-4k60-av1-gpu.json"}) {
        CAPTURE(f);
        json sj = library_scene(f);
        auto c = check(sj);
        CHECK(errors_of(c.findings).empty());
        CHECK_FALSE(has_finding(c.findings, "E_CODEC_CONTAINER"));
        CHECK(c.extension == "mp4");
        CHECK(c.hints["video"]["deepColor"] == true);  // 10-bit
        // The same AV1 in MKV is fine too.
        for (auto& n : sj["nodes"])
            if (n["type"] == "muxer") n["data"] = {{"format", "matroska"}};
        CHECK_FALSE(has_finding(check(sj).findings, "E_CODEC_CONTAINER"));
    }
}
