// Semantic validation against the real FFmpeg build.
#include "helpers.h"

#include <doctest/doctest.h>

using namespace th;

TEST_CASE("valid simple scenes have no errors") {
    auto f = findings(simple_scene("libx264", {{"pixelFormat", "yuv420p"}}, "mp4", "aac"));
    CHECK_FALSE(has_finding(f, "", "error"));
    for (auto& x : f) CHECK_MESSAGE(x["severity"] != "error", x.dump());
}

TEST_CASE("codec/container mismatch is flagged, with a working override") {
    auto j = simple_scene("libx264", json::object(), "webm");
    auto f = findings(j);
    REQUIRE(has_finding(f, "E_CODEC_CONTAINER", "error"));
    for (auto& x : f)
        if (x["code"] == "E_CODEC_CONTAINER") CHECK(x["overridable"] == true);
    j["validationOverrides"] = json::array({{{"code", "E_CODEC_CONTAINER"}, {"nodeId", "mux"}}});
    CHECK(has_finding(findings(j), "E_CODEC_CONTAINER", "warning"));
}

TEST_CASE("10-bit with an 8-bit-only encoder is a contradiction") {
    auto f = findings(simple_scene("mpeg2video", {{"pixelFormat", "yuv420p10le"}}, "mpegts"));
    CHECK(has_finding(f, "E_BITDEPTH", "error"));
}

TEST_CASE("pixel format the encoder doesn't take lists the supported ones") {
    auto f = findings(simple_scene("libx264", {{"pixelFormat", "rgb48le"}}, "matroska"));
    REQUIRE(has_finding(f, "E_PIXFMT_UNSUPPORTED", "error"));
}

TEST_CASE("HDR at 8 bits warns") {
    auto j = simple_scene("libx264", {{"pixelFormat", "yuv420p"}}, "matroska");
    j["nodes"][0]["data"]["colorTransfer"] = "smpte2084";
    CHECK(has_finding(findings(j), "W_HDR_8BIT", "warning"));
}

TEST_CASE("size targets: must be above 0, video only; crf stays, a constant QP is replaced") {
    CHECK(has_finding(findings(simple_scene("libx264", {{"global", {{"targetSizeMB", 0}}}}, "mp4")), "E_TARGET_SIZE", "error"));
    CHECK(has_finding(findings(simple_scene("libx264", {{"global", {{"targetSizeMB", "10"}}}}, "mp4")), "E_FIELD_TYPE", "error"));
    FakeHardware nvidia({"hevc_nvenc"});  // check the named encoder even on a CPU-only runner
    auto crf = findings(simple_scene("libx264", {{"global", {{"targetSizeMB", 10}}}, {"options", {{"crf", "20"}}}}, "mp4"));
    CHECK_FALSE(has_finding(crf, "", "warning"));
    CHECK_FALSE(has_finding(crf, "I_TARGET_SIZE_REPLACES_QUALITY"));
    auto numeric = findings(simple_scene("libx264", {{"global", {{"targetSizeMB", 10}}}, {"options", {{"crf", 18}}}}, "mp4"));
    CHECK(has_finding(numeric, "W_FIELD_TYPE"));
    CHECK(has_finding(numeric, "I_TARGET_SIZE_REPLACES_QUALITY"));
    CHECK(has_finding(findings(simple_scene("libx264", {{"global", {{"targetSizeMB", 10}}}, {"options", {{"qp", "20"}}}}, "mp4")),
                      "I_TARGET_SIZE_REPLACES_QUALITY", "info"));
    CHECK(has_finding(findings(simple_scene("hevc_nvenc", {{"global", {{"targetSizeMB", 10}}}, {"options", {{"rc", "constqp"}, {"cq", "20"}}}}, "mp4")),
                      "I_TARGET_SIZE_REPLACES_QUALITY", "info"));
    CHECK_FALSE(has_finding(findings(simple_scene("hevc_nvenc", {{"global", {{"targetSizeMB", 10}}}, {"options", {{"rc", "vbr"}, {"cq", "20"}}}}, "mp4")),
                            "I_TARGET_SIZE_REPLACES_QUALITY"));
    CHECK(has_finding(findings(simple_scene("libx264", json::object(), "mp4", "aac", {{"global", {{"targetSizeMB", 10}}}})),
                      "W_TARGET_SIZE_AUDIO", "warning"));
    auto ok = findings(simple_scene("libx264", {{"global", {{"targetSizeMB", 9.5}}}}, "mp4", "aac"));
    CHECK_FALSE(has_finding(ok, "", "error"));
    CHECK_FALSE(has_finding(ok, "I_TARGET_SIZE_REPLACES_QUALITY"));
}

TEST_CASE("size targets: refused where they can't hold, for the encoder or for the file") {
    // Encoders that don't keep to a bitrate: lossless, or a rate their profile sets.
    for (auto [enc, mux] : {std::pair{"prores_ks", "mov"}, {"ffv1", "matroska"}, {"dnxhd", "mov"}}) {
        CAPTURE(enc);
        CHECK(has_finding(findings(simple_scene(enc, {{"global", {{"targetSizeMB", 10}}}}, mux)), "E_TARGET_SIZE_UNSUPPORTED", "error"));
    }
    CHECK_FALSE(has_finding(findings(simple_scene("libx264", {{"global", {{"targetSizeMB", 10}}}}, "mp4")), "E_TARGET_SIZE_UNSUPPORTED"));
    // A second video stream in the same file, without a limit of its own, could take it past the limit.
    auto j = simple_scene("libx264", {{"global", {{"targetSizeMB", 10}}}}, "matroska");
    node(j, "venc2", "encoder", {{"encoder", "libx264"}, {"media", "video"}});
    link(j, "vin", "venc2");
    link(j, "venc2", "mux", "in1");
    CHECK(has_finding(findings(j), "E_TARGET_SIZE_SHARED", "error"));
    for (auto& n : j["nodes"])
        if (n["id"] == "venc2") n["data"]["global"] = {{"targetSizeMB", 25}};
    CHECK_FALSE(has_finding(findings(j), "E_TARGET_SIZE_SHARED"));
}

TEST_CASE("SVT-AV1: a bitrate with a max rate can't start; capped CRF can") {
    if (!usable_encoder("libsvtav1")) return;
    auto vbr = simple_scene("libsvtav1", {{"global", {{"bitrate", "2M"}, {"maxrate", "3M"}}}}, "mp4");
    CHECK(has_finding(findings(vbr), "E_SVTAV1_MAXRATE", "error"));
    vbr["nodes"][1]["data"]["global"]["targetSizeMB"] = 10;
    CHECK_FALSE(has_finding(findings(vbr), "E_SVTAV1_MAXRATE"));  // the size limit replaces both rates
    auto capped = simple_scene("libsvtav1", {{"global", {{"maxrate", "60M"}, {"bitrate", "0"}}}, {"options", {{"crf", "35"}}}}, "mp4");
    CHECK_FALSE(has_finding(findings(capped), "E_SVTAV1_MAXRATE"));
    CHECK_FALSE(has_finding(findings(simple_scene("libsvtav1", {{"global", {{"bitrate", "2M"}}}}, "mp4")), "E_SVTAV1_MAXRATE"));
}

TEST_CASE("audio settings cannot change channel count by relabelling or silently select the mix") {
    auto j = simple_scene("libx264", json::object(), "matroska", "pcm_s16le");
    for (auto& n : j["nodes"]) {
        if (n["id"] == "ain") {
            n["data"]["layout51"] = "7.1";
            n["data"]["tracks"] = json::array({4294967296ULL});
        }
        if (n["id"] == "aenc") n["data"]["sampleRate"] = 0;
    }
    auto f = findings(j);
    CHECK(has_finding(f, "E_CHLAYOUT_UNKNOWN", "error"));
    CHECK(has_finding(f, "E_FIELD_TYPE", "error"));
    CHECK(has_finding(f, "E_SAMPLERATE_UNSUPPORTED", "error"));
}

TEST_CASE("missing encoders explain GPL / nonfree / unknown") {
    CHECK(has_finding(findings(simple_scene("libx264", json::object(), "mp4", "libfdk_aac")), "E_ENCODER_NEEDS_NONFREE"));
    CHECK(has_finding(findings(simple_scene("does_not_exist", json::object(), "mp4")), "E_ENCODER_NOT_FOUND"));
}

TEST_CASE("hardware encoders are checked live, not by name") {
    // On an RTX 30-series card av1_nvenc is compiled in but cannot run. Another AV1 encoder
    // then takes its place (test_library.cpp); without that, the scene can't export.
    bool av1 = usable_encoder("av1_nvenc");
    auto f = findings(simple_scene("av1_nvenc", {{"hardwareFallback", false}}, "mp4"));
    CHECK(has_finding(f, "E_ENCODER_UNAVAILABLE") == !av1);
    f = findings(simple_scene("av1_nvenc", json::object(), "mp4"));
    CHECK_FALSE(has_finding(f, "E_ENCODER_UNAVAILABLE"));
    CHECK(has_finding(f, "I_ENCODER_FALLBACK") == !av1);
    if (usable_encoder("hevc_nvenc")) CHECK_FALSE(has_finding(findings(simple_scene("hevc_nvenc", json::object(), "mp4")), "E_ENCODER_UNAVAILABLE"));
}

TEST_CASE("experimental encoders require opt-in") {
    // FFmpeg flags its TrueHD encoder as experimental.
    auto j = simple_scene("libx264", json::object(), "matroska", "truehd");
    CHECK(has_finding(findings(j), "E_EXPERIMENTAL"));
    for (auto& n : j["nodes"])
        if (n["id"] == "aenc") n["data"]["allowExperimental"] = true;
    CHECK_FALSE(has_finding(findings(j), "E_EXPERIMENTAL"));
}

TEST_CASE("filters: unknown names and multi-input filters are rejected") {
    auto j = simple_scene("libx264", json::object(), "matroska");
    node(j, "f", "filter", {{"filter", "no_such_filter"}, {"media", "video"}});
    j["links"][0]["to"]["node"] = "f";
    link(j, "f", "venc");
    CHECK(has_finding(findings(j), "E_FILTER_NOT_FOUND"));
    j["nodes"].back()["data"]["filter"] = "overlay";
    CHECK(has_finding(findings(j), "E_FILTER_NOT_SIMPLE"));
}

TEST_CASE("image formats take one video stream only") {
    CHECK(has_finding(findings(simple_scene("gif", json::object(), "gif", "aac")), "E_IMAGE_STREAMS"));
}

TEST_CASE("summary and extension") {
    rk_scene* s = nullptr;
    auto j = simple_scene("libx264", {{"options", {{"crf", "18"}}}, {"pixelFormat", "yuv420p10le"}}, "matroska", "aac",
                          {{"global", {{"bitrate", "192k"}}}});
    std::string t = j.dump();
    REQUIRE(rk_scene_load_json(ctx(), t.c_str(), &s) == RK_OK);
    CHECK(std::string(rk_scene_summary(s)) == "libx264 CRF 18 10-bit · aac 192k · matroska");
    CHECK(std::string(rk_scene_primary_extension(s)) == "mkv");
    rk_scene_destroy(s);
}

TEST_CASE("summary shows the size limit and only the rate controls that survive it") {
    for (const std::string option : {"qp", "crf"}) {
        auto j = simple_scene("libx264", {{"global", {{"targetSizeMB", 9.5}, {"bitrate", "8M"}}}, {"options", {{option, "18"}}}}, "mp4");
        rk_scene* s = nullptr;
        REQUIRE(rk_scene_load_json(ctx(), j.dump().c_str(), &s) == RK_OK);
        std::string summary = rk_scene_summary(s);
        rk_scene_destroy(s);
        CHECK(summary.find("up to 9.5 MB") != std::string::npos);
        CHECK(summary.find("8M") == std::string::npos);
        CHECK(summary.find("QP") == std::string::npos);
        CHECK((summary.find("CRF 18") != std::string::npos) == (option == "crf"));
    }
}

TEST_CASE("network output at real-time pace beside a file: the editor says the export takes as long as the video") {
    auto j = simple_scene("libx264", json::object(), "matroska");
    node(j, "mux2", "muxer", {{"format", "mpegts"}});
    node(j, "net", "output.network", {{"url", "srt://127.0.0.1:9000"}});
    link(j, "venc", "mux2", "in0");
    link(j, "mux2", "net");
    approve(j);
    CHECK(has_finding(findings(j), "I_NETWORK_REALTIME", "info"));
    for (auto& n : j["nodes"])
        if (n["id"] == "net") n["data"]["realtime"] = false;
    CHECK_FALSE(has_finding(findings(j), "I_NETWORK_REALTIME"));
    // An http(s):// output is as often an upload: not paced unless it says so.
    for (auto& n : j["nodes"])
        if (n["id"] == "net") n["data"] = {{"url", "https://example.com/upload.ts"}};
    approve(j);
    CHECK_FALSE(has_finding(findings(j), "I_NETWORK_REALTIME"));
    for (auto& n : j["nodes"])
        if (n["id"] == "net") n["data"]["realtime"] = "yes";
    CHECK(has_finding(findings(j), "W_FIELD_TYPE", "warning"));
}
