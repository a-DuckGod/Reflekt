"""AAC encoder settings for Reflekt's presets: CPU time, real bitrate and ViSQOL quality.

FFmpeg's native AAC encoder is the slowest part of a fast GPU export (docs/M5-report.md, round 8):
its default 'twoloop' coder used 10-11 CPU-seconds for a minute of 320 kb/s stereo, while NVENC
had already finished the video. Its 'fast' coder costs about half. This measures both coders at
the bitrates the presets use, on real film sound and music, so the choice rests on numbers.

Material, downloaded once (CC BY 3.0, (c) Blender Foundation, hosted by Xiph.Org):
  Sintel trailer soundtrack and the Big Buck Bunny stereo soundtrack, 48 kHz FLAC.
Quality: ViSQOL v3, audio mode (48 kHz; MOS-LQO, about 4.75 at most), Google's visqol-jax.
It is a model of listening tests, not one: read small differences as "no measurable change".

  python tests/bench/aac_quality.py --ffmpeg ffmpeg --out build/aac-bench [--cache DIR]

Writes results.json and summary.md to --out. Needs only the standard library, plus visqol-jax
for the quality column (pip install "visqol-jax @ git+https://github.com/google/visqol.git#subdirectory=jax").
"""
import argparse
import json
import re
import statistics
import subprocess
import sys
import time
import urllib.request
from pathlib import Path

SOURCES = {
    "sintel-trailer": "https://media.xiph.org/sintel/sintel_trailer-audio.flac",
    "bbb": "https://media.xiph.org/BBB/BigBuckBunny-stereo.flac",
}
# (source, start s, length s): orchestral swells, effects, a quiet passage, birdsong and wind.
EXCERPTS = [("sintel-trailer", 3, 12), ("sintel-trailer", 20, 12), ("sintel-trailer", 36, 12),
            ("bbb", 60, 12), ("bbb", 250, 12), ("bbb", 430, 12)]
BITRATES = [320, 256, 192, 160, 128, 96]   # the presets use 320 (YouTube), 256 (Shorts), 160 (Twitch), 96 (Discord)
CODERS = ["twoloop", "fast"]
SPEED_SECONDS = 60                         # a minute of audio for the CPU-time measurement
SPEED_RUNS = 3


def run(cmd):
    p = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if p.returncode != 0:
        sys.exit(f"failed: {' '.join(map(str, cmd))}\n{p.stderr[-2000:]}")
    return p.stdout, p.stderr


def fetch(name, url, cache):
    dst = cache / Path(url).name
    if not dst.exists() or dst.stat().st_size == 0:
        print(f"downloading {url}", flush=True)
        tmp = dst.with_suffix(".part")
        urllib.request.urlretrieve(url, tmp)
        tmp.replace(dst)
    return dst


def encode(ff, wav, out, coder, kbps):
    _, err = run([ff, "-hide_banner", "-nostdin", "-benchmark", "-y", "-i", wav, "-c:a", "aac", "-aac_coder", coder, "-b:a", f"{kbps}k", out])
    m = re.search(r"bench: utime=([\d.]+)s stime=([\d.]+)s rtime=([\d.]+)s", err)
    return float(m.group(1)) + float(m.group(2)) if m else None


def stream_kbps(ffprobe, path):
    out, _ = run([ffprobe, "-v", "error", "-select_streams", "a:0", "-show_entries", "stream=bit_rate", "-of", "csv=p=0", path])
    try:
        return int(out.strip()) / 1000
    except ValueError:
        return None


def visqol_scorer():
    try:
        import visqol_jax
        from visqol_jax import VisqolOptions
    except Exception as e:  # noqa: BLE001 - any import problem means "no quality column"
        print(f"visqol-jax not available ({e}); quality is left out", flush=True)
        return None
    opts = VisqolOptions()  # audio mode, the SVR model the C++ tool uses by default

    def score(ref, deg):
        return float(visqol_jax.visqol_files(str(ref), str(deg), opts).moslqo)
    return score


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ffmpeg", default="ffmpeg")
    ap.add_argument("--ffprobe", default=None)
    ap.add_argument("--out", default="build/aac-bench")
    ap.add_argument("--cache", default=None, help="where the source FLACs are kept between runs")
    a = ap.parse_args()
    ff = a.ffmpeg
    ffprobe = a.ffprobe or str(Path(ff).with_name(Path(ff).name.replace("ffmpeg", "ffprobe")))
    out = Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    cache = Path(a.cache).resolve() if a.cache else out / "sources"
    cache.mkdir(parents=True, exist_ok=True)
    src = {n: fetch(n, u, cache) for n, u in SOURCES.items()}
    version = run([ff, "-hide_banner", "-version"])[0].splitlines()[0]

    # ---- CPU time: one minute of audio (the trailer, then Big Buck Bunny) ----
    speed_wav = out / "speed-ref.wav"
    run([ff, "-hide_banner", "-nostdin", "-y", "-i", src["sintel-trailer"], "-i", src["bbb"], "-filter_complex",
         "[0:a][1:a]concat=n=2:v=0:a=1,aresample=48000,aformat=sample_fmts=s16:channel_layouts=stereo",
         "-t", str(SPEED_SECONDS), "-c:a", "pcm_s16le", speed_wav])
    speed = {}
    for kbps in BITRATES:
        for coder in CODERS:
            t = [encode(ff, speed_wav, out / f"speed-{coder}-{kbps}.m4a", coder, kbps) for _ in range(SPEED_RUNS)]
            speed[f"{coder}-{kbps}"] = {"cpu_s": min(x for x in t if x is not None), "kbps": stream_kbps(ffprobe, out / f"speed-{coder}-{kbps}.m4a")}
            print(f"speed {coder} {kbps}k: {speed[f'{coder}-{kbps}']['cpu_s']:.2f} CPU-s per minute, "
                  f"{speed[f'{coder}-{kbps}']['kbps']} kb/s", flush=True)

    # ---- quality: excerpts encoded, decoded back and scored against the original ----
    score = visqol_scorer()
    quality = {}
    for i, (name, start, length) in enumerate(EXCERPTS):
        ref = out / f"ref-{i}.wav"
        run([ff, "-hide_banner", "-nostdin", "-y", "-ss", str(start), "-t", str(length), "-i", src[name],
             "-af", "aresample=48000", "-ac", "2", "-c:a", "pcm_s16le", ref])
        for kbps in BITRATES:
            for coder in CODERS:
                enc = out / f"ex{i}-{coder}-{kbps}.m4a"
                deg = out / f"ex{i}-{coder}-{kbps}.wav"
                encode(ff, ref, enc, coder, kbps)
                run([ff, "-hide_banner", "-nostdin", "-y", "-i", enc, "-t", str(length), "-af", "aresample=48000", "-ac", "2",
                     "-c:a", "pcm_s16le", deg])
                t0 = time.perf_counter()
                q = score(ref, deg) if score else None
                quality.setdefault(f"{coder}-{kbps}", []).append(q)
                print(f"excerpt {i} ({name} {start}s) {coder} {kbps}k: MOS-LQO {q if q is None else round(q, 3)}"
                      f" ({time.perf_counter() - t0:.1f} s)", flush=True)

    res = {"ffmpeg": version, "excerpts": EXCERPTS, "speed_seconds": SPEED_SECONDS, "speed": speed, "quality": quality}
    (out / "results.json").write_text(json.dumps(res, indent=1), encoding="utf-8")

    def mos(key, f):
        v = [x for x in quality.get(key, []) if x is not None]
        return f"{f(v):.3f}" if v else "–"

    md = ["# AAC coder: speed and quality", "",
          f"{version}. CPU time: best of {SPEED_RUNS} encodes of {SPEED_SECONDS} s of stereo 48 kHz film sound and music. "
          f"Quality: ViSQOL v3 audio mode (MOS-LQO, about 4.75 at most) over {len(EXCERPTS)} excerpts of {EXCERPTS[0][2]} s "
          "from the Sintel trailer and Big Buck Bunny soundtracks (CC BY 3.0, Blender Foundation).", "",
          "| Bitrate | twoloop CPU-s/min | fast CPU-s/min | fast saves | twoloop kb/s | fast kb/s | twoloop MOS mean | fast MOS mean | twoloop MOS worst | fast MOS worst |",
          "|---|---|---|---|---|---|---|---|---|---|"]
    for kbps in BITRATES:
        tl, fa = speed[f"twoloop-{kbps}"], speed[f"fast-{kbps}"]
        save = 1 - fa["cpu_s"] / tl["cpu_s"] if tl["cpu_s"] else None
        md.append(f"| {kbps}k | {tl['cpu_s']:.2f} | {fa['cpu_s']:.2f} | {'–' if save is None else f'{save:.0%}'} | "
                  f"{tl['kbps']:.0f} | {fa['kbps']:.0f} | {mos(f'twoloop-{kbps}', statistics.mean)} | {mos(f'fast-{kbps}', statistics.mean)} | "
                  f"{mos(f'twoloop-{kbps}', min)} | {mos(f'fast-{kbps}', min)} |")
    md += ["", "Per excerpt (MOS-LQO):", "", "| Bitrate / coder | " + " | ".join(f"{n} {s}s" for n, s, _ in EXCERPTS) + " |",
           "|---|" + "---|" * len(EXCERPTS)]
    for kbps in BITRATES:
        for coder in CODERS:
            v = quality.get(f"{coder}-{kbps}", [])
            md.append(f"| {kbps}k {coder} | " + " | ".join("–" if x is None else f"{x:.3f}" for x in v) + " |")
    (out / "summary.md").write_text("\n".join(md) + "\n", encoding="utf-8")
    print("\n".join(md))


if __name__ == "__main__":
    main()
