"""Compares the audio of two exports, quarter second by quarter second.

For the M5 check "after a cancel, the next export's first 0.25 s of audio differs slightly":
export the same sequence twice in Media Encoder, once fresh and once right after cancelling
an export, then

    python tests/bench/audio_diff.py fresh.mp4 after-cancel.mp4

Each window is printed with the difference's level below the signal (dB), or "identical".
The exit code is 0 when the files' decoded audio is identical, 1 otherwise.
"""
import argparse, array, math, os, subprocess, sys


def decode(ffmpeg, path, seconds, rate):
    cmd = [ffmpeg, '-v', 'error', '-i', path, '-map', '0:a:0', '-t', str(seconds), '-ac', '2', '-ar', str(rate),
           '-f', 'f32le', '-c:a', 'pcm_f32le', '-']
    raw = subprocess.run(cmd, check=True, stdout=subprocess.PIPE).stdout
    a = array.array('f')
    a.frombytes(raw[:len(raw) // 4 * 4])
    if sys.byteorder != 'little':
        a.byteswap()
    return a


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('a')
    ap.add_argument('b')
    ap.add_argument('--ffmpeg', default=os.environ.get('FFMPEG', 'ffmpeg'))
    ap.add_argument('--seconds', type=float, default=2.0, help='how much of the start to compare (default 2)')
    ap.add_argument('--window', type=float, default=0.25, help='window length in seconds (default 0.25)')
    ap.add_argument('--rate', type=int, default=48000)
    args = ap.parse_args()

    a = decode(args.ffmpeg, args.a, args.seconds, args.rate)
    b = decode(args.ffmpeg, args.b, args.seconds, args.rate)
    if len(a) != len(b):
        print(f'lengths differ: {len(a) // 2} and {len(b) // 2} samples per channel')
    n = min(len(a), len(b))
    step = int(args.window * args.rate) * 2  # interleaved stereo
    same = len(a) == len(b)
    for start in range(0, n, step):
        end = min(n, start + step)
        sig = sum(x * x for x in a[start:end])
        diff = sum((a[i] - b[i]) ** 2 for i in range(start, end))
        t0, t1 = start / 2 / args.rate, end / 2 / args.rate
        if diff == 0:
            print(f'{t0:6.2f}-{t1:5.2f} s  identical')
            continue
        same = False
        rel = 10 * math.log10(sig / diff) if sig > 0 else 0.0
        peak = max(abs(a[i] - b[i]) for i in range(start, end))
        print(f'{t0:6.2f}-{t1:5.2f} s  differs, {rel:5.1f} dB below the signal, peak difference {peak:.2e}')
    return 0 if same else 1


if __name__ == '__main__':
    sys.exit(main())
