"""Super-whites through Premiere: a test clip, and a check of the export.

M5 couldn't show that luma above 940 survives a 10-bit SDR export in Premiere, because the
bench source had none. This makes a source that has some, and reads an export back.

    python tests/bench/superwhite_check.py make superwhite-bands.mov
        5 s of 1080p60 ProRes 422 HQ, 10-bit, Rec.709 limited range, in four bands from top
        to bottom: luma 64 (black), 940 (white), 1000 and 1019 (super-whites), grey chroma.
    python tests/bench/superwhite_check.py check export.mp4
        Prints each band's average luma at 10 bits and whether it kept its level (within 2).

Import the clip into Premiere on a 1080p60 sequence with nothing on top, and export it with a
10-bit SDR Reflekt preset (P010 path), then again with REFLEKT_PR_VUYA=1 set (float VUYA path).
The exit code of `check` is 0 when every band kept its level.
"""
import argparse, os, re, subprocess, sys

BANDS = [64, 940, 1000, 1019]


def make(ffmpeg, out):
    geq = "geq=lum='if(lt(Y,H/4),64,if(lt(Y,H/2),940,if(lt(Y,3*H/4),1000,1019)))':cb=512:cr=512"
    subprocess.run([ffmpeg, '-v', 'error', '-y', '-f', 'lavfi', '-i', 'color=c=black:s=1920x1080:r=60:d=5,format=yuv422p10le',
                    '-vf', geq + ',setparams=range=tv:colorspace=bt709:color_primaries=bt709:color_trc=bt709',
                    '-c:v', 'prores_ks', '-profile:v', '3', '-pix_fmt', 'yuv422p10le', out], check=True)
    print('wrote', out)
    return check(ffmpeg, out)


def check(ffmpeg, path):
    ok = True
    for i, want in enumerate(BANDS):
        # The middle half of the band, so edges and chroma siting don't count. 10-bit output
        # whatever the file's depth, so the numbers compare with the levels above.
        vf = f'crop=iw:ih/8:0:ih*{i}/4+ih/16,format=yuv420p10le,signalstats,metadata=print:key=lavfi.signalstats.YAVG'
        log = subprocess.run([ffmpeg, '-hide_banner', '-ss', '1', '-i', path, '-vf', vf, '-frames:v', '1', '-f', 'null', '-'],
                             stderr=subprocess.PIPE, text=True).stderr
        m = re.search(r'YAVG=([0-9.]+)', log)
        if not m:
            print(f'band {want}: could not read the file')
            ok = False
            continue
        got = float(m.group(1))
        kept = abs(got - want) <= 2
        ok &= kept
        print(f'band {want:4}: {got:7.1f}  {"kept" if kept else "CHANGED"}')
    return 0 if ok else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('action', choices=['make', 'check'])
    ap.add_argument('file')
    ap.add_argument('--ffmpeg', default=os.environ.get('FFMPEG', 'ffmpeg'))
    a = ap.parse_args()
    return make(a.ffmpeg, a.file) if a.action == 'make' else check(a.ffmpeg, a.file)


if __name__ == '__main__':
    sys.exit(main())
