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

TEST_CASE("missing encoders explain GPL / nonfree / unknown") {
    CHECK(has_finding(findings(simple_scene("libx264", json::object(), "mp4", "libfdk_aac")), "E_ENCODER_NEEDS_NONFREE"));
    CHECK(has_finding(findings(simple_scene("does_not_exist", json::object(), "mp4")), "E_ENCODER_NOT_FOUND"));
}

TEST_CASE("hardware encoders are checked live, not by name") {
    // On an RTX 30-series card av1_nvenc is compiled in but cannot run.
    bool av1 = usable_encoder("av1_nvenc");
    auto f = findings(simple_scene("av1_nvenc", json::object(), "mp4"));
    CHECK(has_finding(f, "E_ENCODER_UNAVAILABLE") == !av1);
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
