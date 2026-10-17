#include "helpers.h"
#include "scene.h"
#include "store.h"
#include "tokens.h"

#include <doctest/doctest.h>

#include <fstream>

using namespace th;

TEST_CASE("filename tokens expand; unknown tokens stay visible") {
    rk::TokenContext c;
    c.host_path = "D:/Exports/My Sequence.mp4";
    c.scene = "YouTube";
    c.ext = "mkv";
    c.width = 1920;
    c.height = 1080;
    c.fps = 59.94;
    std::tm tm{};
    tm.tm_year = 2026 - 1900;
    tm.tm_mon = 9;
    tm.tm_mday = 17;
    tm.tm_hour = 13;
    tm.tm_min = 5;
    tm.tm_sec = 9;
    c.now = std::chrono::system_clock::from_time_t(_mkgmtime(&tm));
    CHECK(rk::expand_tokens("{host_path}", c) == "D:/Exports/My Sequence.mp4");
    CHECK(rk::expand_tokens("{host_dir}/{host_name}-{scene}.{ext}", c) == "D:/Exports/My Sequence-YouTube.mkv");
    CHECK(rk::expand_tokens("{width}x{height}@{fps}", c) == "1920x1080@59.9");
    CHECK(rk::expand_tokens("{nope}", c) == "{nope}");
    CHECK(rk::expand_tokens("{iso_datetime}", c).size() == 15);  // local time, e.g. 20261017T160509
    CHECK(rk::sanitize_filename("D:/x/a:b?c.mp4") == "D:/x/a_b_c.mp4");
}

TEST_CASE("store: atomic save, revision bump, history, optimistic concurrency") {
    auto store = out_dir() / "store-test";
    auto j = scene("Store test");
    j["id"] = "11111111-2222-4333-8444-555555555555";
    node(j, "vin", "input.video", json::object());
    long long rev = 0;
    std::string err;
    REQUIRE(rk::save_scene(store, j.dump(), 0, rev, err));
    CHECK(rev == 1);
    REQUIRE(rk::save_scene(store, j.dump(), 1, rev, err));
    CHECK(rev == 2);
    CHECK(std::filesystem::exists(store / "history" / "11111111-2222-4333-8444-555555555555" / "1.json"));

    // Someone else saved revision 2 meanwhile; a writer that still expects 1 must fail.
    CHECK_FALSE(rk::save_scene(store, j.dump(), 1, rev, err));
    CHECK(err.find("changed on disk") != std::string::npos);

    auto list = json::parse(rk::list_scenes_json(store));
    REQUIRE(list.size() == 1);
    CHECK(list[0]["revision"] == 2);
    CHECK(list[0]["name"] == "Store test");

    // Files from a newer Reflekt are never overwritten.
    j["schemaVersion"] = 5;
    CHECK_FALSE(rk::save_scene(store, j.dump(), 0, rev, err));
}

TEST_CASE("store rejects ids that are not UUIDs (they become file names)") {
    auto j = scene();
    j["id"] = "../../evil";
    long long rev;
    std::string err;
    CHECK_FALSE(rk::save_scene(out_dir() / "store-test2", j.dump(), 0, rev, err));
}

TEST_CASE("library sync: adds new built-ins once, never overwrites, never re-adds after delete") {
    auto store = out_dir() / "store-sync";
    auto lib = out_dir() / "lib-sync";
    std::filesystem::create_directories(lib);
    auto a = scene("Built-in A");
    a["id"] = "aaaaaaaa-0000-4000-8000-000000000001";
    { std::ofstream(lib / "a.json") << a.dump(); }
    std::string err;
    CHECK(rk::sync_library(store, lib, err) == 1);
    CHECK(rk::sync_library(store, lib, err) == 0);  // already offered

    // The user edits A; a later sync must not overwrite it.
    auto edited = a;
    edited["name"] = "My edited A";
    long long rev = 0;
    REQUIRE(rk::save_scene(store, edited.dump(), 0, rev, err));
    CHECK(rk::sync_library(store, lib, err) == 0);
    CHECK(json::parse(*rk::read_text_file(rk::scene_path(store, a["id"])))["name"] == "My edited A");

    // An update ships built-in B: it appears; A is still not touched.
    auto b = scene("Built-in B");
    b["id"] = "bbbbbbbb-0000-4000-8000-000000000002";
    { std::ofstream(lib / "b.json") << b.dump(); }
    CHECK(rk::sync_library(store, lib, err) == 1);

    // The user deletes B: it stays deleted.
    std::filesystem::remove(rk::scene_path(store, b["id"]));
    CHECK(rk::sync_library(store, lib, err) == 0);
    CHECK_FALSE(std::filesystem::exists(rk::scene_path(store, b["id"])));
}
