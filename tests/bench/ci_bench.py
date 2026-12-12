"""Engine benchmark for CI runners (no GPU): what Reflekt itself costs, on any machine.

Sections:
  engine   Reflekt's transcode engine against the ffmpeg command line: same source, same CPU
           encoder settings, run in turns. Shows Reflekt's own overhead (decode, filter graph,
           queues, threads, muxing) as a speed ratio, plus file size and PSNR-Y of both.
  formats  Reflekt's handling of each frame format Premiere hands over (plain copy, Reflekt's
           SIMD converters, swscale), in ms per frame on the host's thread and the filter thread,
           from the timing lines of `reflekt-cli encode --static-source --null`. The encoder is
           rawvideo, so nothing else limits the pipeline.
  size     The size limit ("targetSizeMB"): how close x264, x265 and SVT-AV1 land to a target on the
           engine's grainy source, which never lets an encoder coast under its budget.
  audio    CPU time of Reflekt's audio path against the ffmpeg command line: a real soundtrack (the
           Sintel trailer, CC BY 3.0 Blender Foundation) to AAC 320k with each coder, beside a tiny
           video both sides encode alike. Answers how much of an export's audio thread is the encoder.

With --base, a second build (for example main) is measured in turns with --build, so a change
can be compared on the same machine in the same minutes (shared CI runners are noisy).

  python tests/bench/ci_bench.py --build build --out build/ci-bench [--base build-base]
                                 [--seconds 10] [--runs 3] [--sections engine,formats,size,audio] [--smoke]

Writes results.json and summary.md (Markdown tables) to --out. Standard library only.
"""
import argparse
import copy
import ctypes
import json
import os
import platform
import re
import statistics
import subprocess
import sys
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TEMPLATE = ROOT / "tests" / "bench" / "scenes" / "bench-b3.json"
EXE = ".exe" if os.name == "nt" else ""

AAC = {"encoder": "aac", "media": "audio", "sampleRate": 48000, "channelLayout": "stereo", "global": {"bitrate": "320k"}}
PCM = {"encoder": "pcm_s24le", "media": "audio", "sampleRate": 48000, "channelLayout": "stereo"}
FLAC = {"encoder": "flac", "media": "audio", "sampleRate": 48000, "channelLayout": "stereo"}
MP4 = {"format": "mp4", "options": {"movflags": "+faststart"}, "chapters": "none"}
MOV = {"format": "mov", "chapters": "none"}
MKV = {"format": "matroska", "chapters": "none"}
A_AAC = "-c:a aac -b:a 320k -ar 48000 -ac 2"
A_PCM = "-c:a pcm_s24le -ar 48000 -ac 2"
A_FLAC = "-c:a flac -ar 48000 -ac 2"

# Each case: the scene's video encoder node and the ffmpeg arguments that ask for the same.
ENGINE = [
    dict(id="x264", title="libx264 medium, VBR 20 Mb/s", ext="mp4", pix="yuv420p", aenc=AAC, mux=MP4,
         venc={"encoder": "libx264", "media": "video", "pixelFormat": "yuv420p",
               "global": {"bitrate": "20M", "maxrate": "30M", "bufsize": "40M", "g": 60},
               "options": {"preset": "medium", "profile": "high"}},
         ff=f"-c:v libx264 -preset medium -profile:v high -b:v 20M -maxrate 30M -bufsize 40M -g 60 -pix_fmt yuv420p {A_AAC} -movflags +faststart"),
    dict(id="x265", title="libx265 fast, CRF 24, 10-bit", ext="mp4", pix="yuv420p10le", aenc=AAC, mux=MP4,
         venc={"encoder": "libx265", "media": "video", "pixelFormat": "yuv420p10le", "global": {"g": 60},
               "options": {"preset": "fast", "crf": "24"}},
         ff=f"-c:v libx265 -preset fast -crf 24 -g 60 -pix_fmt yuv420p10le {A_AAC} -movflags +faststart"),
    dict(id="svtav1", title="SVT-AV1 preset 10, CRF 35, 10-bit", ext="mp4", pix="yuv420p10le", aenc=AAC, mux=MP4,
         venc={"encoder": "libsvtav1", "media": "video", "pixelFormat": "yuv420p10le", "global": {"g": 120},
               "options": {"preset": "10", "crf": "35"}},
         ff=f"-c:v libsvtav1 -preset 10 -crf 35 -g 120 -pix_fmt yuv420p10le {A_AAC} -movflags +faststart"),
    dict(id="prores", title="ProRes 422 HQ (prores_ks)", ext="mov", pix="yuv422p10le", aenc=PCM, mux=MOV,
         venc={"encoder": "prores_ks", "media": "video", "pixelFormat": "yuv422p10le", "options": {"profile": "3", "vendor": "apl0"}},
         ff=f"-c:v prores_ks -profile:v 3 -vendor apl0 -pix_fmt yuv422p10le {A_PCM}"),
    dict(id="dnxhr", title="DNxHR HQ", ext="mov", pix="yuv422p", aenc=PCM, mux=MOV,
         venc={"encoder": "dnxhd", "media": "video", "pixelFormat": "yuv422p", "options": {"profile": "dnxhr_hq"}},
         ff=f"-c:v dnxhd -profile:v dnxhr_hq -pix_fmt yuv422p {A_PCM}"),
    dict(id="ffv1", title="FFV1 lossless (16 slices)", ext="mkv", pix="yuv420p", aenc=FLAC, mux=MKV,
         venc={"encoder": "ffv1", "media": "video", "pixelFormat": "yuv420p", "options": {"level": "3", "slices": "16", "slicecrc": "1"}},
         ff=f"-c:v ffv1 -level 3 -slices 16 -slicecrc 1 -pix_fmt yuv420p {A_FLAC}"),
]

# Frame formats the plug-in asks Premiere for, and what each export path does with them.
FORMATS = [
    dict(id="sdr8-planar", pix="yuv420p", out="yuv420p", hdr=False, title="8-bit 4:2:0 planar (copy)"),
    dict(id="sdr8-vuya", pix="vuya8", out="yuv420p", hdr=False, title="VUYA 8-bit -> 4:2:0 (Reflekt's SIMD converter)"),
    dict(id="sdr8-bgra", pix="bgra8", out="yuv420p", hdr=False, title="BGRA 8-bit -> 4:2:0 (swscale)"),
    dict(id="sdr10-p010", pix="p010", out="p010le", hdr=False, title="P010 (copy)"),
    dict(id="sdr10-vuyaf", pix="vuya32f", out="yuv420p10le", hdr=False, title="VUYA float -> 10-bit 4:2:0"),
    dict(id="hdr-bgra16", pix="bgra16", out="yuv420p10le", hdr=True, title="BGRA 16-bit PQ -> 10-bit 4:2:0"),
    dict(id="hdr-bgra32f", pix="bgra32f", out="yuv420p10le", hdr=True, title="BGRA float PQ -> 10-bit 4:2:0"),
]
SIZES = [("1080p", "1920x1080", 240), ("4K", "3840x2160", 90)]

# Size limits in megabits per second of the whole file, so the targets scale with --seconds.
SIZE_CASES = [
    dict(id="x264", title="libx264 medium", pix="yuv420p",
         venc={"encoder": "libx264", "media": "video", "pixelFormat": "yuv420p", "global": {"g": 60}, "options": {"preset": "medium"}}),
    dict(id="x265", title="libx265 fast, 10-bit", pix="yuv420p10le",
         venc={"encoder": "libx265", "media": "video", "pixelFormat": "yuv420p10le", "global": {"g": 60}, "options": {"preset": "fast"}}),
    dict(id="svtav1", title="SVT-AV1 preset 10, 10-bit", pix="yuv420p10le",
         venc={"encoder": "libsvtav1", "media": "video", "pixelFormat": "yuv420p10le", "global": {"g": 120}, "options": {"preset": "10"}}),
]
SIZE_MBPS = [2.4, 8.0]
AAC128 = {"encoder": "aac", "media": "audio", "sampleRate": 48000, "channelLayout": "stereo", "global": {"bitrate": "128k"}}

AUDIO_SECONDS = None  # the whole soundtrack; 5 s with --smoke
SOUNDTRACK = ("sintel-trailer.flac", "https://media.xiph.org/sintel/sintel_trailer-audio.flac")
AUDIO_CASES = [("video only", None, "-an"), ("AAC 320k twoloop", {}, "-c:a aac -b:a 320k -ar 48000 -ac 2"),
               ("AAC 320k fast", {"aac_coder": "fast"}, "-c:a aac -b:a 320k -aac_coder fast -ar 48000 -ac 2")]

TIMING = re.compile(r"video timing per frame \(([^)]*)\): host push ([\d.]+) ms copy \+ ([\d.]+) ms waiting for queue room; "
                    r"filter ([\d.]+) ms \+ ([\d.]+) ms waiting for the encoder; encoder ([\d.]+) ms")
ANSI = re.compile(r"\x1b\[[0-9;]*m")


def run(cmd, timeout=1800):
    t = time.perf_counter()
    p = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout)
    return p.returncode, p.stdout, ANSI.sub("", p.stderr), time.perf_counter() - t


def cpu_seconds(p):
    """User + kernel CPU time of a finished Popen (Windows: from its process handle)."""
    if os.name != "nt":
        return None
    from ctypes import wintypes
    ft = [wintypes.FILETIME() for _ in range(4)]
    if not ctypes.windll.kernel32.GetProcessTimes(wintypes.HANDLE(int(p._handle)), *[ctypes.byref(f) for f in ft]):
        return None
    return sum(((f.dwHighDateTime << 32) | f.dwLowDateTime) / 1e7 for f in ft[2:])


def run_cpu(cmd, timeout=1800):
    t = time.perf_counter()
    p = subprocess.Popen([str(c) for c in cmd], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf-8", errors="replace")
    so, se = p.communicate(timeout=timeout)
    return p.returncode, so, ANSI.sub("", se), time.perf_counter() - t, cpu_seconds(p)


def median(v):
    v = [x for x in v if x is not None]
    return statistics.median(v) if v else None


def fmt(v, digits=1):
    return "–" if v is None else f"{v:.{digits}f}"


def scene_from(template, sid, name, venc, aenc, mux, vin=None):
    s = copy.deepcopy(template)
    s["id"], s["name"], s["description"] = sid, name, "CI benchmark scene (generated by tests/bench/ci_bench.py)."
    s.pop("quick", None)
    nodes = []
    for n in s["nodes"]:
        if n["id"] == "venc":
            n["data"], n["label"] = venc, venc["encoder"]
        elif n["id"] == "vin" and vin is not None:
            n["data"] = vin
        elif n["id"] == "aenc":
            if aenc is None:
                continue
            n["data"], n["label"] = aenc, aenc["encoder"]
        elif n["id"] == "ain" and aenc is None:
            continue
        elif n["id"] == "mux":
            n["data"], n["label"] = mux, mux["format"]
        nodes.append(n)
    s["nodes"] = nodes
    ids = {n["id"] for n in nodes}
    s["links"] = [l for l in s["links"] if l["from"]["node"] in ids and l["to"]["node"] in ids]
    return s


class Build:
    def __init__(self, path, label):
        self.dir = Path(path).resolve()
        self.label = label
        self.cli = self.dir / "bin" / f"reflekt-cli{EXE}"
        if not self.cli.exists():
            sys.exit(f"{self.cli} not found")


def system_info(ffmpeg):
    info = {"os": platform.platform(), "machine": platform.machine(), "cpus": os.cpu_count(), "python": platform.python_version()}
    if os.name == "nt":
        rc, out, _, _ = run(["powershell", "-NoProfile", "-Command", "(Get-CimInstance Win32_Processor | Select-Object -First 1).Name"])
        if rc == 0 and out.strip():
            info["cpu"] = out.strip()
    else:
        try:
            for line in open("/proc/cpuinfo", encoding="utf-8"):
                if line.startswith("model name"):
                    info["cpu"] = line.split(":", 1)[1].strip()
                    break
        except OSError:
            pass
    rc, out, _, _ = run([ffmpeg, "-hide_banner", "-version"])
    info["ffmpeg"] = out.splitlines()[0] if out else "?"
    return info


def psnr_y(ffmpeg, out_file, src, pix):
    # Same colour labels on both sides (else FFmpeg converts one side's matrix first), and both
    # renumbered by frame index in a 1/60 time base: MKV stores millisecond timestamps (0, 16, 33
    # ms after rounding), and the psnr filter pairs each frame with the last reference frame at
    # or before it, so two frames in three would be scored against their neighbours.
    tags = "setparams=colorspace=bt709:color_trc=bt709:color_primaries=bt709:range=tv"
    lavfi = (f"[0:v]settb=1/60,setpts=N,{tags},format={pix}[d];"
             f"[1:v]settb=1/60,setpts=N,{tags},format={pix}[r];[d][r]psnr")
    rc, _, err, _ = run([ffmpeg, "-hide_banner", "-i", out_file, "-i", src, "-lavfi", lavfi, "-f", "null", "-"])
    m = re.search(r"PSNR y:(inf|[\d.]+)", err)
    if not m:
        return None
    return float("inf") if m.group(1) == "inf" else float(m.group(1))


def engine_source(ffmpeg, work, seconds):
    src = work / f"source-1080p60-{seconds}s-prores.mov"
    if not src.exists():
        print(f"making the source ({seconds} s 1080p60 ProRes 422 HQ 10-bit with grain)", flush=True)
        rc, _, err, _ = run([ffmpeg, "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=1920x1080:rate=60,noise=alls=12:allf=t+u",
                             "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000", "-t", str(seconds), "-map", "0:v", "-map", "1:a",
                             "-c:v", "prores_ks", "-profile:v", "3", "-pix_fmt", "yuv422p10le", "-c:a", "pcm_s24le", src])
        if rc != 0:
            sys.exit("could not make the source: " + err)
    return src


def engine(builds, ffmpeg, work, seconds, runs, template):
    src = engine_source(ffmpeg, work, seconds)
    frames = seconds * 60
    rows = []
    for c in ENGINE:
        scene = work / f"engine-{c['id']}.json"
        scene.write_text(json.dumps(scene_from(template, "7e000000-0000-4000-8000-00000000c1" + f"{ENGINE.index(c):02d}",
                                               "CI bench · " + c["title"], c["venc"], c["aenc"], c["mux"]), indent=1), encoding="utf-8")
        times = {b.label: [] for b in builds}
        times["ffmpeg"] = []
        outs = {}
        errors = []
        for i in range(runs):
            jobs = [(b.label, b) for b in builds] + [("ffmpeg", None)]
            if i % 2:
                jobs.reverse()  # alternate the order so drift on the runner hits every side alike
            for label, b in jobs:
                out = work / f"{c['id']}-{label}.{c['ext']}"
                out.unlink(missing_ok=True)
                if b:
                    rc, so, se, secs = run([b.cli, "transcode", scene, "-i", src, "-o", out])
                else:
                    rc, so, se, secs = run([ffmpeg, "-v", "error", "-y", "-i", src, *c["ff"].split(), out])
                if rc != 0 or not out.exists():
                    errors.append(f"{label}: exit {rc}: {(se or so).strip()[-400:]}")
                    continue
                times[label].append(secs)
                outs[label] = out
            print(f"  {c['id']} run {i + 1}/{runs}: " + ", ".join(f"{k} {v[-1]:.2f}s" for k, v in times.items() if v), flush=True)
        row = {"case": c["id"], "title": c["title"], "frames": frames, "errors": errors, "sides": {}}
        for label, t in times.items():
            if not t:
                continue
            out = outs[label]
            # Speed from the best run: on a shared runner other tenants only ever add time (one CI run
            # had two of ffmpeg's three x265 encodes 20-40 % slow, which moved the median by 17 %).
            row["sides"][label] = {"seconds": t, "median_s": median(t), "best_s": min(t), "fps": frames / min(t),
                                   "fps_median": frames / median(t),
                                   "mb": out.stat().st_size / 1e6, "psnr_y": psnr_y(ffmpeg, out, src, c["pix"])}
        rows.append(row)
        if errors:
            print("  errors: " + "; ".join(errors), flush=True)
    return {"source": f"{seconds} s 1080p60 ProRes 422 HQ 10-bit, grain + 440 Hz tone", "runs": runs, "rows": rows}


def formats(builds, work, runs, template):
    rows = []
    for c in FORMATS:
        vin = {"colorRange": "tv", "alpha": "drop"}
        if c["hdr"]:
            vin.update(colorSpace="bt2020nc", colorPrimaries="bt2020", colorTransfer="smpte2084")
        else:
            vin.update(colorSpace="bt709", colorPrimaries="bt709", colorTransfer="bt709")
        venc = {"encoder": "rawvideo", "media": "video", "pixelFormat": c["out"]}
        scene = work / f"format-{c['id']}.json"
        scene.write_text(json.dumps(scene_from(template, "7e000000-0000-4000-8000-00000000c2" + f"{FORMATS.index(c):02d}",
                                               "CI bench · " + c["title"], venc, None, {"format": "nut"}, vin), indent=1), encoding="utf-8")
        for size_name, size, nframes in SIZES:
            per = {b.label: {"push": [], "filter": [], "fps": []} for b in builds}
            errors = []
            for i in range(runs):
                order = builds if i % 2 == 0 else list(reversed(builds))
                for b in order:
                    cmd = [b.cli, "encode", scene, "--null", "--static-source", "--pix", c["pix"], "--size", size, "--frames", nframes,
                           "--fps", "60/1", "--audio", "none"]
                    if c["hdr"]:
                        cmd += ["--matrix", "bt2020nc", "--primaries", "bt2020", "--trc", "smpte2084", "--range", "tv"]
                    rc, so, se, _ = run(cmd)
                    m = TIMING.search(se)
                    f = re.search(r"encode_fps=([\d.]+)", so)
                    if rc != 0 or not m:
                        errors.append(f"{b.label}: exit {rc}: {(se or so).strip()[-400:]}")
                        continue
                    per[b.label]["push"].append(float(m.group(2)))
                    per[b.label]["filter"].append(float(m.group(4)))
                    per[b.label]["fps"].append(float(f.group(1)) if f else None)
            row = {"case": c["id"], "title": c["title"], "size": size_name, "frames": nframes, "errors": errors, "sides": {}}
            for label, v in per.items():
                if v["push"]:
                    row["sides"][label] = {"push_ms": median(v["push"]), "filter_ms": median(v["filter"]),
                                           "total_ms": median([p + f for p, f in zip(v["push"], v["filter"])]), "fps": median(v["fps"]),
                                           "runs": v}
            rows.append(row)
            print(f"  {c['id']} {size_name}: " + ", ".join(f"{k} push {s['push_ms']:.2f} + filter {s['filter_ms']:.2f} ms"
                                                          for k, s in row["sides"].items()) + ("  ERR " + "; ".join(errors) if errors else ""),
                  flush=True)
    return {"runs": runs, "rows": rows}


def size_limit(build, ffmpeg, work, seconds, template):
    """One encode per case and target (single-pass rate control is deterministic enough): the
    file's size against the target, and its PSNR-Y."""
    src = engine_source(ffmpeg, work, seconds)
    rows = []
    for c in SIZE_CASES:
        for mbps in SIZE_MBPS:
            target = round(mbps * seconds / 8, 3)
            venc = copy.deepcopy(c["venc"])
            venc["global"]["targetSizeMB"] = target
            sid = "7e000000-0000-4000-8000-00000000c3" + f"{SIZE_CASES.index(c) * len(SIZE_MBPS) + SIZE_MBPS.index(mbps):02d}"
            scene = work / f"size-{c['id']}-{mbps}.json"
            scene.write_text(json.dumps(scene_from(template, sid, f"CI bench · {c['title']} in {target} MB", venc, AAC128, MP4), indent=1),
                             encoding="utf-8")
            out = work / f"size-{c['id']}-{mbps}.mp4"
            out.unlink(missing_ok=True)
            rc, so, se, secs = run([build.cli, "transcode", scene, "-i", src, "-o", out])
            row = {"case": c["id"], "title": c["title"], "target_mb": target, "errors": []}
            m = re.search(r"fitting [\d.]+ MB over [\d.]+ s: video (\d+) kb/s, audio (\d+) kb/s", se + so)
            if rc != 0 or not out.exists():
                row["errors"].append(f"exit {rc}: {(se or so).strip()[-400:]}")
            else:
                mb = out.stat().st_size / 1e6
                row.update(mb=mb, ratio=mb / target, fps=seconds * 60 / secs, psnr_y=psnr_y(ffmpeg, out, src, c["pix"]),
                           video_kbps=int(m.group(1)) if m else None)
            rows.append(row)
            print(f"  {c['id']} {target} MB: " + (f"{row['mb']:.3f} MB ({row['ratio']:.1%})" if "mb" in row else "; ".join(row["errors"])),
                  flush=True)
    return {"source": f"{seconds} s 1080p60 with grain, AAC 128k", "rows": rows}


def audio(builds, ffmpeg, work, runs, template):
    flac = work / SOUNDTRACK[0]
    if not flac.exists():
        print("downloading " + SOUNDTRACK[1], flush=True)
        urllib.request.urlretrieve(SOUNDTRACK[1], flac)
    src = work / f"audio-source{'-smoke' if AUDIO_SECONDS else ''}.mkv"
    if not src.exists():
        trim = ["-t", str(AUDIO_SECONDS)] if AUDIO_SECONDS else []
        rc, _, err, _ = run([ffmpeg, "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=60", "-i", flac, "-shortest", *trim,
                             "-map", "0:v", "-map", "1:a", "-c:v", "ffv1", "-pix_fmt", "yuv420p", "-c:a", "flac", src])
        if rc != 0:
            sys.exit("could not make the audio source: " + err)
    ffprobe = Path(ffmpeg).with_name(Path(ffmpeg).name.replace("ffmpeg", "ffprobe"))
    rc, out, _, _ = run([ffprobe, "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", src])
    minutes = float(out.strip()) / 60
    venc = {"encoder": "ffv1", "media": "video", "pixelFormat": "yuv420p"}
    rows = []
    for name, opts, ff in AUDIO_CASES:
        aenc = None if opts is None else dict(AAC, options=opts) if opts else AAC
        scene = work / f"audio-{AUDIO_CASES.index((name, opts, ff))}.json"
        scene.write_text(json.dumps(scene_from(template, "7e000000-0000-4000-8000-00000000c4" + f"{AUDIO_CASES.index((name, opts, ff)):02d}",
                                               "CI bench · audio · " + name, venc, aenc, MKV), indent=1), encoding="utf-8")
        cpu = {b.label: [] for b in builds}
        cpu["ffmpeg"] = []
        errors = []
        for i in range(runs):
            jobs = [(b.label, b) for b in builds] + [("ffmpeg", None)]
            if i % 2:
                jobs.reverse()
            for label, b in jobs:
                out = work / f"audio-{label}.mkv"
                out.unlink(missing_ok=True)
                cmd = [b.cli, "transcode", scene, "-i", src, "-o", out] if b else \
                      [ffmpeg, "-v", "error", "-y", "-i", src, "-c:v", "ffv1", "-pix_fmt", "yuv420p", *ff.split(), out]
                rc, so, se, _, c = run_cpu(cmd)
                if rc != 0 or not out.exists() or c is None:
                    errors.append(f"{label}: exit {rc}: {(se or so).strip()[-400:]}")
                    continue
                cpu[label].append(c)
        rows.append({"case": name, "errors": errors, "cpu_s": {k: median(v) for k, v in cpu.items() if v}, "runs": cpu})
        print(f"  {name}: " + ", ".join(f"{k} {median(v):.2f} CPU-s" for k, v in cpu.items() if v), flush=True)
    return {"source": f"Sintel trailer soundtrack ({minutes * 60:.0f} s, 48 kHz stereo FLAC) beside a 320x180 FFV1 video",
            "minutes": minutes, "runs": runs, "rows": rows}


def markdown(res, builds):
    head = builds[0].label
    md = ["# Reflekt CI benchmark", ""]
    si = res["system"]
    md += [f"Runner: {si.get('cpu', '?')}, {si['cpus']} logical CPUs, {si['os']}. {si['ffmpeg']}.", ""]
    if "engine" in res:
        e = res["engine"]
        md += ["## Engine overhead: Reflekt vs the ffmpeg command line", "",
               f"Source: {e['source']}. Same encoder settings on both sides, {e['runs']} runs each in turns; speed from each "
               "side's fastest run (process start included on both sides), since other jobs on a shared runner only add time.", ""]
        sides = [b.label for b in builds] + ["ffmpeg"]
        hdr = "| Encoder | " + " | ".join(f"{s} fps" for s in sides) + f" | {head} ÷ ffmpeg speed |"
        if len(builds) > 1:
            hdr += f" {head} ÷ {builds[1].label} speed |"
        hdr += " " + " | ".join(f"{s} MB" for s in sides) + " | " + " | ".join(f"{s} PSNR-Y" for s in sides) + " |"
        md += [hdr, "|" + "---|" * (hdr.count("|") - 1)]
        for r in e["rows"]:
            sd = r["sides"]
            cells = [r["title"]] + [fmt(sd[s]["fps"]) if s in sd else "fail" for s in sides]
            ratio = sd[head]["fps"] / sd["ffmpeg"]["fps"] if head in sd and "ffmpeg" in sd else None
            cells.append(fmt(ratio, 3))
            if len(builds) > 1:
                b = builds[1].label
                cells.append(fmt(sd[head]["fps"] / sd[b]["fps"], 3) if head in sd and b in sd else "–")
            cells += [fmt(sd[s]["mb"]) if s in sd else "–" for s in sides]
            cells += [("inf" if sd[s]["psnr_y"] == float("inf") else fmt(sd[s]["psnr_y"], 2)) if s in sd else "–" for s in sides]
            md.append("| " + " | ".join(cells) + " |")
        errs = [f"{r['case']}: {x}" for r in e["rows"] for x in r["errors"]]
        if errs:
            md += ["", "Errors:", ""] + [f"- `{x[:300]}`" for x in errs]
        md.append("")
    if "formats" in res:
        f = res["formats"]
        md += ["## Frame formats from Premiere: Reflekt's own work per frame", "",
               "`reflekt-cli encode --static-source --null` into rawvideo, so only Reflekt's handling is measured: "
               "**push** = the host's thread (copy, or Reflekt's SIMD conversion), **filter** = the filter thread (swscale). "
               f"Median of {f['runs']} runs, ms per frame.", ""]
        if len(builds) == 1:
            md += ["| Format from Premiere | Size | push ms | filter ms | total ms |", "|---|---|---|---|---|"]
            for r in f["rows"]:
                s = r["sides"].get(head)
                md.append(f"| {r['title']} | {r['size']} | " + (" | ".join(fmt(s[k], 2) for k in ("push_ms", "filter_ms", "total_ms")) if s else "fail | – | –") + " |")
        else:
            b = builds[1].label
            md += [f"| Format from Premiere | Size | {head} push | {head} filter | {b} push | {b} filter | total {head} ÷ {b} |",
                   "|---|---|---|---|---|---|---|"]
            for r in f["rows"]:
                s, t = r["sides"].get(head), r["sides"].get(b)
                ratio = s["total_ms"] / t["total_ms"] if s and t and t["total_ms"] else None
                md.append(f"| {r['title']} | {r['size']} | {fmt(s and s['push_ms'], 2)} | {fmt(s and s['filter_ms'], 2)} | "
                          f"{fmt(t and t['push_ms'], 2)} | {fmt(t and t['filter_ms'], 2)} | {fmt(ratio, 3)} |")
        errs = [f"{r['case']} {r['size']}: {x}" for r in f["rows"] for x in r["errors"]]
        if errs:
            md += ["", "Errors:", ""] + [f"- `{x[:300]}`" for x in errs]
        md.append("")
    if "size" in res:
        s = res["size"]
        md += ["## Size limit: file size against the target", "",
               f"Source: {s['source']}. One single-pass encode per row with `global.targetSizeMB` ({head}); MB = 1,000,000 bytes.", "",
               "| Encoder | Target MB | File MB | File ÷ target | Video kb/s set | PSNR-Y | fps |", "|---|---|---|---|---|---|---|"]
        for r in s["rows"]:
            if "mb" in r:
                md.append(f"| {r['title']} | {r['target_mb']:g} | {r['mb']:.3f} | {r['ratio']:.1%}{'' if r['ratio'] <= 1 else ' **over**'} | "
                          f"{r['video_kbps'] or '–'} | {fmt(r['psnr_y'], 2)} | {fmt(r['fps'])} |")
            else:
                md.append(f"| {r['title']} | {r['target_mb']:g} | fail | – | – | – | – |")
        errs = [f"{r['case']} {r['target_mb']}: {x}" for r in s["rows"] for x in r["errors"]]
        if errs:
            md += ["", "Errors:", ""] + [f"- `{x[:300]}`" for x in errs]
        md.append("")
    if "audio" in res:
        a = res["audio"]
        sides = [b.label for b in builds] + ["ffmpeg"]
        md += ["## Audio path: CPU time per minute of sound", "",
               f"Source: {a['source']}. Process CPU time (user + kernel), median of {a['runs']} runs, divided by the minutes of sound. "
               "The AAC rows' extra over the video-only row is what the audio costs.", "",
               "| Case | " + " | ".join(f"{s} CPU-s/min" for s in sides) + " | " + " | ".join(f"{s} audio only" for s in sides) + " |",
               "|" + "---|" * (1 + 2 * len(sides))]
        base = next((r for r in a["rows"] if r["case"] == "video only"), None)
        for r in a["rows"]:
            cells = [r["case"]] + [fmt(r["cpu_s"][s] / a["minutes"], 2) if s in r["cpu_s"] else "fail" for s in sides]
            for s in sides:
                if r is base or not base or s not in r["cpu_s"] or s not in base["cpu_s"]:
                    cells.append("–")
                else:
                    cells.append(fmt((r["cpu_s"][s] - base["cpu_s"][s]) / a["minutes"], 2))
            md.append("| " + " | ".join(cells) + " |")
        errs = [f"{r['case']}: {x}" for r in a["rows"] for x in r["errors"]]
        if errs:
            md += ["", "Errors:", ""] + [f"- `{x[:300]}`" for x in errs]
        md.append("")
    return "\n".join(md)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", default=str(ROOT / "build"))
    ap.add_argument("--base", help="a second build to compare with, measured in turns")
    ap.add_argument("--build-label", default="reflekt")
    ap.add_argument("--base-label", default="base")
    ap.add_argument("--ffmpeg", default=str(ROOT / "third_party" / "ffmpeg" / "bin" / f"ffmpeg{EXE}"))
    ap.add_argument("--out", default=str(ROOT / "build" / "ci-bench"))
    ap.add_argument("--seconds", type=int, default=10)
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--sections", default="engine,formats,size,audio")
    ap.add_argument("--smoke", action="store_true", help="tiny sizes, one run: checks the script, measures nothing")
    a = ap.parse_args()
    if a.smoke:
        global SIZES, AUDIO_SECONDS
        a.seconds, a.runs = 1, 1
        SIZES = [("small", "320x180", 8)]
        AUDIO_SECONDS = 5

    if a.base and a.base_label == a.build_label:
        a.base_label += "-base"
    builds = [Build(a.build, a.build_label)] + ([Build(a.base, a.base_label)] if a.base else [])
    work = Path(a.out).resolve()
    work.mkdir(parents=True, exist_ok=True)
    template = json.loads(TEMPLATE.read_text(encoding="utf-8"))
    sections = {s.strip() for s in a.sections.split(",") if s.strip()}
    res = {"system": system_info(a.ffmpeg), "builds": {b.label: str(b.dir) for b in builds}}
    print(json.dumps(res["system"]), flush=True)
    if "engine" in sections:
        print("engine overhead", flush=True)
        res["engine"] = engine(builds, a.ffmpeg, work, a.seconds, a.runs, template)
    if "formats" in sections:
        print("frame formats", flush=True)
        res["formats"] = formats(builds, work, a.runs, template)
    if "size" in sections:
        print("size limit", flush=True)
        res["size"] = size_limit(builds[0], a.ffmpeg, work, a.seconds, template)
    if "audio" in sections:
        print("audio path", flush=True)
        res["audio"] = audio(builds, a.ffmpeg, work, a.runs, template)
    (work / "results.json").write_text(json.dumps(res, indent=1, default=str), encoding="utf-8")
    md = markdown(res, builds)
    (work / "summary.md").write_text(md, encoding="utf-8")
    print(md)
    failed = any(r["errors"] for sec in ("engine", "formats", "size", "audio") if sec in res for r in res[sec]["rows"])
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
