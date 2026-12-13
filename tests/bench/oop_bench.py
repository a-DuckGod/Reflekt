#!/usr/bin/env python3
"""Encoding inside the host against encoding in reflekt-encoder.exe (the separate process).

Both sides run `reflekt-cli encode` with the same scene, frames and settings; `--out-of-process`
sends every frame and audio block through the plug-in's channels (a copy into shared memory and
one round trip per push, see include/reflekt/encoder_ipc.h), exactly as Premiere's exporter does
with REFLEKT_PR_OUT_OF_PROCESS=1. The two sides take turns, so runner noise hits both alike.

  python tests/bench/oop_bench.py --build build [--runs 3] [--out build/oop-bench] [--smoke]

Cases:
  encode  real presets with a moving picture and stereo audio (output discarded, so the disk
          doesn't add noise): where the encoder sets the pace.
  ceiling rawvideo, the same frame over and over, no audio: nothing but Reflekt's handling,
          so this is the most frames per second each side can take from the host.
"""
import argparse
import json
import os
import re
import statistics
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EXE = ".exe" if os.name == "nt" else ""

ENCODE = [
    # id, title, scene file, --pix, frames
    ("x264", "H.264 x264 medium 20 Mb/s + AAC (bench-b3)", "tests/bench/scenes/bench-b3.json", "yuv420p", 600),
    ("hevc", "YouTube 1080p60 HEVC preset, x265 on a PC without NVIDIA", "library/youtube-1080p60-nvenc-hevc.json", "p010", 180),
    ("av1", "YouTube 1080p60 AV1 (SVT-AV1) preset", "library/youtube-1080p60-av1-svt.json", "p010", 240),
    ("prores", "ProRes 422 HQ master + PCM", "library/master-prores-422hq.json", "p010", 600),
]
CEILING = [
    # id, title, --pix, output pixel format, size, frames
    ("raw-1080-8", "1080p 8-bit 4:2:0 frames", "yuv420p", "yuv420p", "1920x1080", 1800),
    ("raw-1080-10", "1080p 10-bit P010 frames", "p010", "p010le", "1920x1080", 1800),
    ("raw-4k-10", "4K 10-bit P010 frames", "p010", "p010le", "3840x2160", 600),
]
WALL = re.compile(r"wall=([\d.]+)s")
STARTUP = re.compile(r"start-up ([\d.]+)s")
COPY = re.compile(r"copy to shared memory ([\d.]+)s")


def run(cmd):
    p = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=3600)
    return p.returncode, p.stdout, p.stderr


def ceiling_scene(work, cid, out_pix):
    s = json.loads((ROOT / "tests/bench/scenes/bench-b3.json").read_text(encoding="utf-8"))
    s["id"] = "7e000000-0000-4000-8000-0000000c0" + f"{[c[0] for c in CEILING].index(cid):03d}"
    s["name"] = "OOP bench · rawvideo"
    s.pop("quick", None)
    nodes = []
    for n in s["nodes"]:
        if n["id"] in ("aenc", "ain"):
            continue
        if n["id"] == "venc":
            n["data"] = {"encoder": "rawvideo", "media": "video", "pixelFormat": out_pix}
        elif n["id"] == "mux":
            n["data"] = {"format": "nut"}
        nodes.append(n)
    ids = {n["id"] for n in nodes}
    s["nodes"] = nodes
    s["links"] = [l for l in s["links"] if l["from"]["node"] in ids and l["to"]["node"] in ids]
    path = work / f"ceiling-{cid}.json"
    path.write_text(json.dumps(s, indent=1), encoding="utf-8")
    return path


def measure(cli, scene, base_args, frames, runs, work, cid):
    sides = {"in": {"wall": []}, "oop": {"wall": [], "startup": [], "copy": []}}
    errors = []
    for i in range(runs):
        for side in (("in", "oop") if i % 2 == 0 else ("oop", "in")):
            cmd = [cli, "encode", scene, "--null", "-o", work / f"{cid}-{side}.out", "--frames", frames, "--fps", "60/1"] + base_args
            if side == "oop":
                cmd.append("--out-of-process")
            rc, so, se = run(cmd)
            m = WALL.search(so)
            if rc != 0 or not m:
                errors.append(f"{side}: exit {rc}: {(se or so).strip()[-500:]}")
                continue
            sides[side]["wall"].append(float(m.group(1)))
            if side == "oop":
                sides[side]["startup"].append(float(STARTUP.search(so).group(1)))
                sides[side]["copy"].append(float(COPY.search(so).group(1)))
    row = {"frames": frames, "errors": errors}
    for side, v in sides.items():
        if v["wall"]:
            row[side] = {k: statistics.median(x) for k, x in v.items() if x}
            row[side]["fps"] = frames / row[side]["wall"]
            row[side]["all_wall"] = v["wall"]
    if "in" in row and "oop" in row:
        row["ratio"] = row["oop"]["wall"] / row["in"]["wall"]
        row["copy_ms_per_frame"] = row["oop"]["copy"] / frames * 1000
    return row


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", default="build")
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--out", default="build/oop-bench")
    ap.add_argument("--smoke", action="store_true", help="a few frames per case, to check the script")
    ap.add_argument("--cases", default="", help="comma-separated case ids to run (default: all)")
    ap.add_argument("--frames", type=int, default=0, help="frames per case instead of each case's own count")
    a = ap.parse_args()
    cli = (ROOT / a.build / "bin" / f"reflekt-cli{EXE}").resolve()
    work = (ROOT / a.out).resolve()
    work.mkdir(parents=True, exist_ok=True)
    res = {"encode": {}, "ceiling": {}, "cpus": os.cpu_count()}
    only = {c for c in a.cases.split(",") if c}
    for cid, title, scene, pix, frames in ENCODE:
        if only and cid not in only:
            continue
        frames = 10 if a.smoke else a.frames or frames
        print(f"encode {cid}: {title}", flush=True)
        row = measure(cli, ROOT / scene, ["--pix", pix, "--size", "1920x1080", "--audio", "stereo"], frames, 1 if a.smoke else a.runs, work, cid)
        row["title"] = title
        res["encode"][cid] = row
        print("  " + json.dumps({k: v for k, v in row.items() if k != "title"}), flush=True)
    for cid, title, pix, out_pix, size, frames in CEILING:
        if only and cid not in only:
            continue
        frames = 10 if a.smoke else a.frames or frames
        print(f"ceiling {cid}: {title}", flush=True)
        scene = ceiling_scene(work, cid, out_pix)
        row = measure(cli, scene, ["--pix", pix, "--size", size, "--audio", "none", "--static-source"], frames, 1 if a.smoke else a.runs, work, cid)
        row["title"] = title
        res["ceiling"][cid] = row
        print("  " + json.dumps({k: v for k, v in row.items() if k != "title"}), flush=True)
    (work / "results.json").write_text(json.dumps(res, indent=1), encoding="utf-8")

    def f(v, d=1):
        return "–" if v is None else f"{v:.{d}f}"

    md = [f"## Inside the host against the separate encoder process ({res['cpus']} CPUs, median of {a.runs} runs each, in turns)", "",
          "### Real presets (moving picture, stereo audio)", "",
          "| Case | Frames | Inside: s (fps) | Separate process: s (fps) | Separate ÷ inside | Start-up | Copy per frame |", "|---|---|---|---|---|---|---|"]
    notices = []
    for group, rows in (("encode", res["encode"]), ("ceiling", res["ceiling"])):
        if group == "ceiling":
            md += ["", "### Most frames per second the host can hand over (rawvideo, nothing encoded)", "",
                   "| Frames | Count | Inside: s (fps) | Separate process: s (fps) | Separate ÷ inside | Start-up | Copy per frame |", "|---|---|---|---|---|---|---|"]
        for cid, r in rows.items():
            i, o = r.get("in"), r.get("oop")
            md.append(f"| {r['title']} | {r['frames']} | {f(i and i['wall'], 2)} ({f(i and i['fps'])}) | {f(o and o['wall'], 2)} ({f(o and o['fps'])}) | "
                      f"{f(r.get('ratio'), 3)} | {f(o and o['startup'], 2)} s | {f(r.get('copy_ms_per_frame'), 2)} ms |")
            notices.append(f"{group} {cid}: inside {f(i and i['fps'])} fps, separate {f(o and o['fps'])} fps, ratio {f(r.get('ratio'), 3)}, "
                           f"start-up {f(o and o['startup'], 2)} s, copy {f(r.get('copy_ms_per_frame'), 2)} ms/frame"
                           + (f", errors: {r['errors'][0][:200]}" if r["errors"] else ""))
    md += ["", "Separate ÷ inside above 1 means the separate process took longer. Start-up is starting reflekt-encoder.exe and its core, "
           "once per export. The output is discarded on both sides."]
    (work / "summary.md").write_text("\n".join(md) + "\n", encoding="utf-8")
    print("\n".join(md))
    if os.environ.get("GITHUB_ACTIONS"):
        for n in notices:
            print(f"::notice title=oop-bench::{n}")
    failed = any(r["errors"] for g in (res["encode"], res["ceiling"]) for r in g.values())
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
