#!/usr/bin/env python3
"""Runs a command with a real local streaming server (MediaMTX) listening.

    python tests/streaming/mediamtx.py run -- <command> [args...]

Downloads a pinned MediaMTX release (checked against its SHA-256), starts it on
127.0.0.1 with RTMP on :1935 and SRT on :8890, and records every stream it
receives to MPEG-TS (its fragmented-MP4 recorder
holds back the last frame of every stream). Then it runs the command with these set:

    REFLEKT_STREAM_RTMP        rtmp://127.0.0.1:1935
    REFLEKT_STREAM_SRT         srt://127.0.0.1:8890
    REFLEKT_STREAM_RECORDINGS  folder with one subfolder of recordings per stream path
    REFLEKT_STREAM_ARRIVALS    file where the bytes each stream path has received so far
                               are logged as they grow (read from the server's API every
                               100 ms), one "seconds<TAB>path<TAB>bytes" line each

The streaming tests (tests/test_streaming.cpp) skip without them. The server is
stopped afterwards; when the command fails, the server's log is printed.
Exit code: the command's.
"""
import hashlib
import json
import io
import os
import platform
import shutil
import socket
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import urllib.request
import zipfile

VERSION = "v1.22.1"
# From the release's checksums.sha256.
ASSETS = {
    ("Linux", "x86_64"): ("linux_amd64.tar.gz", "654fefeaefacec7af6b439ab918cddef24189111a50a6df23ee29aa0c0c31d13"),
    ("Windows", "AMD64"): ("windows_amd64.zip", "6e089bab90e6bc95ac1493665935c27c6f0c317df085785f14ed704c366b80a2"),
}
RTMP_PORT, SRT_PORT, API_PORT = 1935, 8890, 9997

CONFIG = """\
logLevel: debug
logDestinations: [stdout]
readTimeout: 10s
writeTimeout: 10s
api: true
apiAddress: 127.0.0.1:{api}
rtsp: false
hls: false
webrtc: false
moq: false
playback: false
rtmp: true
rtmpAddress: 127.0.0.1:{rtmp}
srt: true
srtAddress: 127.0.0.1:{srt}
pathDefaults:
  record: true
  recordPath: {rec}/%path/%Y-%m-%d_%H-%M-%S-%f_%z
  recordFormat: mpegts
  recordPartDuration: 100ms
  recordSegmentDuration: 1h
  recordDeleteAfter: 0s
paths:
  all_others:
"""


def binary(cache_dir):
    key = (platform.system(), platform.machine())
    if key not in ASSETS:
        sys.exit(f"mediamtx.py: no MediaMTX build pinned for {key}")
    suffix, sha = ASSETS[key]
    exe = os.path.join(cache_dir, "mediamtx.exe" if key[0] == "Windows" else "mediamtx")
    stamp = os.path.join(cache_dir, "VERSION")
    if os.path.exists(exe) and os.path.exists(stamp) and open(stamp).read().strip() == sha:
        return exe
    url = f"https://github.com/bluenviron/mediamtx/releases/download/{VERSION}/mediamtx_{VERSION}_{suffix}"
    print(f"mediamtx.py: downloading {url}", flush=True)
    data = None
    for attempt in range(3):
        try:
            with urllib.request.urlopen(url, timeout=60) as r:
                data = r.read()
            break
        except OSError as e:
            print(f"mediamtx.py: download failed ({e}); retrying", flush=True)
            time.sleep(5)
    if data is None:
        sys.exit("mediamtx.py: could not download MediaMTX")
    got = hashlib.sha256(data).hexdigest()
    if got != sha:
        sys.exit(f"mediamtx.py: checksum mismatch for {url}: {got}")
    os.makedirs(cache_dir, exist_ok=True)
    name = os.path.basename(exe)
    if suffix.endswith(".zip"):
        with zipfile.ZipFile(io.BytesIO(data)) as z, open(exe, "wb") as f:
            f.write(z.read(name))
    else:
        with tarfile.open(fileobj=io.BytesIO(data)) as t, open(exe, "wb") as f:
            f.write(t.extractfile(name).read())
        os.chmod(exe, 0o755)
    with open(stamp, "w") as f:
        f.write(sha)
    return exe


def watch_arrivals(path, stop):
    """Logs each stream path's bytesReceived whenever it grows: how fast the server
    receives a stream, which the recording alone doesn't show (it is written after the
    server has worked out the stream's tracks)."""
    last = {}
    t0 = time.monotonic()
    with open(path, "w", encoding="utf-8") as out:
        while not stop.is_set():
            try:
                with urllib.request.urlopen(f"http://127.0.0.1:{API_PORT}/v3/paths/list?itemsPerPage=1000", timeout=2) as r:
                    items = json.load(r).get("items", [])
            except Exception:
                items = []
            now = time.monotonic() - t0
            for it in items:
                name, got = it.get("name", ""), int(it.get("bytesReceived", 0))
                if got != last.get(name):
                    last[name] = got
                    out.write(f"{now:.3f}\t{name}\t{got}\n")
            out.flush()
            stop.wait(0.1)


def wait_port(port, proc, seconds=20):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if proc.poll() is not None:
            return False
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=1):
                return True
        except OSError:
            time.sleep(0.2)
    return False


def main():
    if len(sys.argv) < 4 or sys.argv[1] != "run" or sys.argv[2] != "--":
        sys.exit(__doc__)
    cmd = sys.argv[3:]
    cache = os.environ.get("REFLEKT_MEDIAMTX_CACHE") or os.path.join(tempfile.gettempdir(), "reflekt-mediamtx-" + VERSION)
    exe = binary(cache)

    work = tempfile.mkdtemp(prefix="reflekt-mediamtx-")
    rec = os.path.join(work, "recordings")
    os.makedirs(rec)
    conf = os.path.join(work, "mediamtx.yml")
    with open(conf, "w") as f:
        f.write(CONFIG.format(api=API_PORT, rtmp=RTMP_PORT, srt=SRT_PORT, rec=rec.replace("\\", "/")))
    log_path = os.path.join(work, "mediamtx.log")
    log = open(log_path, "wb")
    server = subprocess.Popen([exe, conf], stdout=log, stderr=subprocess.STDOUT, cwd=work)

    rc = 1
    try:
        # SRT listens on UDP, so its port can't be probed by connecting: the API and RTMP
        # ports opening means the server has finished starting all of them.
        if not (wait_port(API_PORT, server) and wait_port(RTMP_PORT, server)):
            print("mediamtx.py: the server did not start", flush=True)
        else:
            print(f"mediamtx.py: MediaMTX {VERSION} running (RTMP :{RTMP_PORT}, SRT :{SRT_PORT}), recording to {rec}", flush=True)
            arrivals = os.path.join(work, "arrivals.tsv")
            stop = threading.Event()
            watcher = threading.Thread(target=watch_arrivals, args=(arrivals, stop), daemon=True)
            watcher.start()
            env = dict(os.environ,
                       REFLEKT_STREAM_RTMP=f"rtmp://127.0.0.1:{RTMP_PORT}",
                       REFLEKT_STREAM_SRT=f"srt://127.0.0.1:{SRT_PORT}",
                       REFLEKT_STREAM_RECORDINGS=rec,
                       REFLEKT_STREAM_ARRIVALS=arrivals)
            try:
                rc = subprocess.call(cmd, env=env)
            finally:
                stop.set()
                watcher.join(5)
    finally:
        alive = server.poll() is None
        if alive:
            server.terminate()
            try:
                server.wait(10)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait()
        log.close()
        if rc != 0 or not alive:
            print("---- MediaMTX log ----", flush=True)
            with open(log_path, "rb") as f:
                sys.stdout.write(f.read().decode("utf-8", "replace"))
            print("---- end of MediaMTX log ----", flush=True)
            if not alive and rc == 0:
                print("mediamtx.py: the server exited while the tests ran", flush=True)
                rc = 1
        shutil.rmtree(work, ignore_errors=True)
    sys.exit(rc)


if __name__ == "__main__":
    main()
