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
# x264/x265 where the hand-over costs the most next to the encode: the fastest presets, 4K, 10-bit
# input and the 16 bytes/pixel float VUYA frames Premiere hands to 4:2:2 and 4:4:4 scenes, with a
# usual preset beside them. Moving picture, no audio, output discarded.
WORST = [
    # id, title, encoder, preset, crf, --pix, output pixel format, size, frames
    ("x264-uf-1080-8", "x264 ultrafast, 1080p, 8-bit 4:2:0", "libx264", "ultrafast", 23, "yuv420p", "yuv420p", "1920x1080", 3000),
    ("x264-uf-1080-10", "x264 ultrafast, 1080p, 10-bit 4:2:0 (P010 in)", "libx264", "ultrafast", 23, "p010", "yuv420p10le", "1920x1080", 3000),
    ("x264-uf-1080-422", "x264 ultrafast, 1080p, 10-bit 4:2:2 (float in)", "libx264", "ultrafast", 23, "vuya32f", "yuv422p10le", "1920x1080", 1800),
    ("x264-uf-1080-444", "x264 ultrafast, 1080p, 10-bit 4:4:4 (float in)", "libx264", "ultrafast", 23, "vuya32f", "yuv444p10le", "1920x1080", 1800),
    ("x264-uf-4k-8", "x264 ultrafast, 4K, 8-bit 4:2:0", "libx264", "ultrafast", 23, "yuv420p", "yuv420p", "3840x2160", 900),
    ("x264-uf-4k-10", "x264 ultrafast, 4K, 10-bit 4:2:0 (P010 in)", "libx264", "ultrafast", 23, "p010", "yuv420p10le", "3840x2160", 900),
    ("x264-uf-4k-422", "x264 ultrafast, 4K, 10-bit 4:2:2 (float in)", "libx264", "ultrafast", 23, "vuya32f", "yuv422p10le", "3840x2160", 600),
    ("x264-uf-4k-444", "x264 ultrafast, 4K, 10-bit 4:4:4 (float in)", "libx264", "ultrafast", 23, "vuya32f", "yuv444p10le", "3840x2160", 600),
    ("x264-sf-1080-8", "x264 superfast, 1080p, 8-bit 4:2:0", "libx264", "superfast", 23, "yuv420p", "yuv420p", "1920x1080", 2000),
    ("x264-sf-4k-10", "x264 superfast, 4K, 10-bit 4:2:0 (P010 in)", "libx264", "superfast", 23, "p010", "yuv420p10le", "3840x2160", 600),
    ("x264-sf-4k-422", "x264 superfast, 4K, 10-bit 4:2:2 (float in)", "libx264", "superfast", 23, "vuya32f", "yuv422p10le", "3840x2160", 400),
    ("x264-med-1080-8", "x264 medium, 1080p, 8-bit 4:2:0", "libx264", "medium", 18, "yuv420p", "yuv420p", "1920x1080", 600),
    ("x264-med-4k-10", "x264 medium, 4K, 10-bit 4:2:0 (P010 in)", "libx264", "medium", 18, "p010", "yuv420p10le", "3840x2160", 150),
    ("x264-med-4k-422", "x264 medium, 4K, 10-bit 4:2:2 (float in)", "libx264", "medium", 18, "vuya32f", "yuv422p10le", "3840x2160", 120),
    ("x265-uf-1080-10", "x265 ultrafast, 1080p, 10-bit 4:2:0 (P010 in)", "libx265", "ultrafast", 23, "p010", "yuv420p10le", "1920x1080", 1200),
    ("x265-uf-1080-422", "x265 ultrafast, 1080p, 10-bit 4:2:2 (float in)", "libx265", "ultrafast", 23, "vuya32f", "yuv422p10le", "1920x1080", 900),
    ("x265-uf-1080-444", "x265 ultrafast, 1080p, 10-bit 4:4:4 (float in)", "libx265", "ultrafast", 23, "vuya32f", "yuv444p10le", "1920x1080", 900),
    ("x265-uf-4k-10", "x265 ultrafast, 4K, 10-bit 4:2:0 (P010 in)", "libx265", "ultrafast", 23, "p010", "yuv420p10le", "3840x2160", 300),
    ("x265-uf-4k-422", "x265 ultrafast, 4K, 10-bit 4:2:2 (float in)", "libx265", "ultrafast", 23, "vuya32f", "yuv422p10le", "3840x2160", 300),
    ("x265-uf-4k-444", "x265 ultrafast, 4K, 10-bit 4:4:4 (float in)", "libx265", "ultrafast", 23, "vuya32f", "yuv444p10le", "3840x2160", 300),
    ("x265-med-1080-10", "x265 medium, 1080p, 10-bit 4:2:0 (P010 in)", "libx265", "medium", 18, "p010", "yuv420p10le", "1920x1080", 240),
    ("x265-med-4k-422", "x265 medium, 4K, 10-bit 4:2:2 (float in)", "libx265", "medium", 18, "vuya32f", "yuv422p10le", "3840x2160", 60),
]
WALL = re.compile(r"wall=([\d.]+)s")
STARTUP = re.compile(r"start-up ([\d.]+)s")
COPY = re.compile(r"copy to shared memory ([\d.]+)s")
SYNTH = re.compile(r"synthetic source ([\d.]+)s")
PUSH = re.compile(r"push incl. back-pressure ([\d.]+)s")
HOSTCPU = re.compile(r"host thread cpu ([\d.]+)s")


def run(cmd, env=None):
    full = dict(os.environ, **env) if env else None
    p = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=3600, env=full)
    return p.returncode, p.stdout, p.stderr


def video_only_scene(work, name, num, venc, mux):
    s = json.loads((ROOT / "tests/bench/scenes/bench-b3.json").read_text(encoding="utf-8"))
    s["id"] = "7e000000-0000-4000-8000-0000000c" + f"{num:04d}"
    s["name"] = "OOP bench · " + name
    s.pop("quick", None)
    nodes = []
    for n in s["nodes"]:
        if n["id"] in ("aenc", "ain"):
            continue
        if n["id"] == "venc":
            n["data"] = venc
        elif n["id"] == "mux":
            n["data"] = mux
        nodes.append(n)
    ids = {n["id"] for n in nodes}
    s["nodes"] = nodes
    s["links"] = [l for l in s["links"] if l["from"]["node"] in ids and l["to"]["node"] in ids]
    path = work / f"{name}.json"
    path.write_text(json.dumps(s, indent=1), encoding="utf-8")
    return path


def ceiling_scene(work, cid, out_pix):
    return video_only_scene(work, f"ceiling-{cid}", [c[0] for c in CEILING].index(cid),
                            {"encoder": "rawvideo", "media": "video", "pixelFormat": out_pix}, {"format": "nut"})


def worst_scene(work, cid, enc, preset, crf, out_pix, mux="matroska"):
    return video_only_scene(work, f"worst-{cid}-{mux}", 100 + [c[0] for c in WORST].index(cid),
                            {"encoder": enc, "media": "video", "pixelFormat": out_pix,
                             "global": {"g": 60}, "options": {"preset": preset, "crf": str(crf)}},
                            {"format": mux})


def sha256(path):
    import hashlib
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def verify(cli, scene, base_args, frames, work, cid):
    """Encodes `frames` frames to a file inside the host twice and in the separate process once.
    The separate process must give the same bytes; the second inside run shows whether the
    encoder repeats itself at all (if it doesn't, the comparison can't say anything)."""
    out, errors = {}, []
    for name, oop in (("in1", False), ("in2", False), ("oop", True)):
        path = work / f"verify-{cid}-{name}.nut"
        if path.exists():
            path.unlink()
        cmd = [cli, "encode", scene, "-o", path, "--frames", frames, "--fps", "60/1"] + base_args + (["--out-of-process"] if oop else [])
        rc, so, se = run(cmd)
        if rc != 0 or not path.exists():
            errors.append(f"{name}: exit {rc}: {(se or so).strip()[-300:]}")
            continue
        out[name] = sha256(path)
        path.unlink()
    row = {"frames": frames, "errors": errors, "hashes": out}
    if len(out) == 3:
        row["deterministic"] = out["in1"] == out["in2"]
        row["same"] = out["oop"] == out["in1"]
    return row


def measure(cli, scene, base_args, frames, runs, work, cid, variants=None):
    """variants: {name: env} for extra separate-process runs (experiments), reported as "oop-<name>"."""
    variants = variants or {}
    envs = {"in": None, "oop": None, **{f"oop-{k}": v for k, v in variants.items()}}
    sides = {k: ({"wall": [], "synth": [], "push": [], "cpu": []} if k == "in" else {"wall": [], "startup": [], "copy": [], "synth": [], "push": [], "cpu": []}) for k in envs}
    errors = []
    order = list(envs)
    for i in range(runs):
        for side in (order if i % 2 == 0 else order[::-1]):
            cmd = [cli, "encode", scene, "--null", "-o", work / f"{cid}-{side}.out", "--frames", frames, "--fps", "60/1"] + base_args
            if side != "in":
                cmd.append("--out-of-process")
            rc, so, se = run(cmd, envs[side])
            m = WALL.search(so)
            if rc != 0 or not m:
                errors.append(f"{side}: exit {rc}: {(se or so).strip()[-500:]}")
                continue
            sides[side]["wall"].append(float(m.group(1)))
            for key, rx in (("synth", SYNTH), ("push", PUSH), ("cpu", HOSTCPU)):
                if mm := rx.search(so):
                    sides[side][key].append(float(mm.group(1)))
            if side != "in":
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
    for k in variants:
        if "in" in row and f"oop-{k}" in row:
            row[f"ratio-{k}"] = row[f"oop-{k}"]["wall"] / row["in"]["wall"]
    return row


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", default="build")
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--out", default="build/oop-bench")
    ap.add_argument("--smoke", action="store_true", help="a few frames per case, to check the script")
    ap.add_argument("--cases", default="", help="comma-separated case ids to run (default: all)")
    ap.add_argument("--frames", type=int, default=0, help="frames per case instead of each case's own count")
    ap.add_argument("--verify-frames", type=int, default=0, help="before timing x264/x265, check the separate process writes the same file (this many frames)")
    ap.add_argument("--oop-variants", default="", help='experiments: "name:VAR=1,VAR2=2;name2:VAR=3" extra separate-process runs with these environment variables')
    ap.add_argument("--source-ring", type=int, default=0, help="time the x264/x265 cases with N frames rendered up front and cycled (cheap source)")
    ap.add_argument("--shard", default="1/1", help="k/n: run only every n-th selected case, starting at the k-th")
    a = ap.parse_args()
    variants = {}
    for part in filter(None, a.oop_variants.split(";")):
        name, _, kv = part.partition(":")
        variants[name] = dict(x.split("=", 1) for x in kv.split(",") if x)
    cli = (ROOT / a.build / "bin" / f"reflekt-cli{EXE}").resolve()
    work = (ROOT / a.out).resolve()
    work.mkdir(parents=True, exist_ok=True)
    res = {"encode": {}, "ceiling": {}, "worst": {}, "verify": {}, "cpus": os.cpu_count()}
    only = {c for c in a.cases.split(",") if c}
    groups = {"encode": [c[0] for c in ENCODE], "ceiling": [c[0] for c in CEILING], "worst": [c[0] for c in WORST]}
    for g, ids in groups.items():
        if g in only:
            only |= set(ids)
    if not only:
        only = set(groups["encode"] + groups["ceiling"])
    picked = [c for ids in groups.values() for c in ids if c in only]
    k, n = (int(x) for x in a.shard.split("/"))
    only = set(picked[k - 1::n])
    for cid, title, scene, pix, frames in ENCODE:
        if cid not in only:
            continue
        frames = 10 if a.smoke else a.frames or frames
        print(f"encode {cid}: {title}", flush=True)
        row = measure(cli, ROOT / scene, ["--pix", pix, "--size", "1920x1080", "--audio", "stereo"], frames, 1 if a.smoke else a.runs, work, cid)
        row["title"] = title
        res["encode"][cid] = row
        print("  " + json.dumps({k: v for k, v in row.items() if k != "title"}), flush=True)
    for cid, title, pix, out_pix, size, frames in CEILING:
        if cid not in only:
            continue
        frames = 10 if a.smoke else a.frames or frames
        print(f"ceiling {cid}: {title}", flush=True)
        scene = ceiling_scene(work, cid, out_pix)
        row = measure(cli, scene, ["--pix", pix, "--size", size, "--audio", "none", "--static-source"], frames, 1 if a.smoke else a.runs, work, cid)
        row["title"] = title
        res["ceiling"][cid] = row
        print("  " + json.dumps({k: v for k, v in row.items() if k != "title"}), flush=True)
    for cid, title, enc, preset, crf, pix, out_pix, size, frames in WORST:
        if cid not in only:
            continue
        if a.verify_frames and not a.smoke:
            v = verify(cli, worst_scene(work, cid, enc, preset, crf, out_pix, "nut"), ["--pix", pix, "--size", size, "--audio", "none"],
                       a.verify_frames, work, cid)
            res["verify"][cid] = v
            print(f"verify {cid}: " + json.dumps(v), flush=True)
        frames = 10 if a.smoke else a.frames or frames
        print(f"worst {cid}: {title}", flush=True)
        scene = worst_scene(work, cid, enc, preset, crf, out_pix)
        ring = ["--source-ring", a.source_ring] if a.source_ring else []
        row = measure(cli, scene, ["--pix", pix, "--size", size, "--audio", "none"] + ring, frames, 1 if a.smoke else a.runs, work, cid, variants)
        row["title"] = title
        res["worst"][cid] = row
        print("  " + json.dumps({k: v for k, v in row.items() if k != "title"}), flush=True)
    (work / "results.json").write_text(json.dumps(res, indent=1), encoding="utf-8")

    def f(v, d=1):
        return "–" if v is None else f"{v:.{d}f}"

    md = [f"## Inside the host against the separate encoder process ({res['cpus']} CPUs, median of {a.runs} runs each, in turns, shard {a.shard})"]
    notices = []
    for group, rows in (("encode", res["encode"]), ("ceiling", res["ceiling"]), ("worst", res["worst"])):
        if not rows:
            continue
        if group == "encode":
            md += ["", "### Real presets (moving picture, stereo audio)", "",
                   "| Case | Frames | Inside: s (fps) | Separate process: s (fps) | Separate ÷ inside | Start-up | Copy per frame |", "|---|---|---|---|---|---|---|"]
        if group == "worst":
            md += ["", "### x264 and x265 at the settings where the hand-over costs the most", "",
                   "| Case | Frames | Inside: s (fps) | Separate process: s (fps) | Separate ÷ inside | Start-up | Copy per frame |", "|---|---|---|---|---|---|---|"]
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
    if res["verify"]:
        md += ["", "### Same output in both places", "", "| Case | Frames | Same file | Inside repeats itself |", "|---|---|---|---|"]
        for cid, v in res["verify"].items():
            md.append(f"| {cid} | {v['frames']} | {'yes' if v.get('same') else 'NO' if 'same' in v else 'error'} | {'yes' if v.get('deterministic') else 'no' if 'deterministic' in v else '–'} |")
            notices.append(f"verify {cid}: same={v.get('same')} deterministic={v.get('deterministic')}" + (f", errors: {v['errors'][0][:200]}" if v["errors"] else ""))
    md += ["", "Separate ÷ inside above 1 means the separate process took longer. Start-up is starting reflekt-encoder.exe and its core, "
           "once per export. The output is discarded on both sides."]
    (work / "summary.md").write_text("\n".join(md) + "\n", encoding="utf-8")
    print("\n".join(md))
    if os.environ.get("GITHUB_ACTIONS"):
        for n in notices:
            print(f"::notice title=oop-bench::{n}")
    failed = any(r["errors"] for g in (res["encode"], res["ceiling"], res["worst"]) for r in g.values())
    # A difference counts only where the encoder repeats itself inside the host.
    failed = failed or any(v["errors"] or (v.get("deterministic") and not v.get("same")) for v in res["verify"].values())
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
