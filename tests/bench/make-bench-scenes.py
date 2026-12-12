"""Writes the M5 benchmark scenes (tests/bench/scenes/*.json) from a library scene.

Each one matches a Premiere Pro export setting at the same rate (VBR 1-pass, target
20 Mb/s, max 30 Mb/s, AAC 320 kb/s, MP4) so speed, size and VMAF compare like for like.
Not shipped: they are installed into a test machine's store by hand for the benchmark.
"""
import copy, json, os

here = os.path.dirname(os.path.abspath(__file__))
base = json.load(open(os.path.join(here, '..', '..', 'library', 'twitch-archive-nvenc-h264.json'), encoding='utf-8'))

def scene(n, name, desc, venc, pix, options, extra_global=None, ffv1=False, rate=('20M', '30M', '40M')):
    s = copy.deepcopy(base)
    s['id'] = '7e000000-0000-4000-8000-0000000000b%d' % n
    s['name'] = 'Benchmark · ' + name
    s['description'] = desc
    s['tags'] = ['benchmark']
    s.pop('quick', None)
    v = next(x for x in s['nodes'] if x['id'] == 'venc')
    v['label'] = venc
    v['data'] = {'encoder': venc, 'media': 'video', 'pixelFormat': pix,
                 'global': {'bitrate': rate[0], 'maxrate': rate[1], 'bufsize': rate[2], 'g': 60, **(extra_global or {})},
                 'options': options}
    a = next(x for x in s['nodes'] if x['id'] == 'aenc')
    a['data']['global'] = {'bitrate': '320k'}
    if ffv1:
        v['data'] = {'encoder': 'ffv1', 'media': 'video', 'pixelFormat': pix, 'options': {'level': '3', 'slices': '16', 'slicecrc': '1'}}
        a['label'] = 'flac'
        a['data'] = {'encoder': 'flac', 'media': 'audio', 'sampleRate': 48000, 'channelLayout': 'stereo'}
        m = next(x for x in s['nodes'] if x['id'] == 'mux')
        m['label'] = 'matroska'
        m['data'] = {'format': 'matroska', 'chapters': 'none'}
    return s

scenes = [
    # p4 without B-frames (like Premiere's own H.264 HW export): 447 fps vs 237 for p5
    # with FFmpeg's default 3 B-frames on the 1080p60 bench sequence (NVENC-bound),
    # VMAF 97.87 vs 97.82 and PSNR-Y 53.45 vs 53.06 dB at the same 20 Mb/s.
    scene(1, 'H.264 NVENC 20 Mb/s', 'Benchmark: h264_nvenc VBR 20/30 Mb/s, preset p4, no B-frames, High. Compare with Premiere H.264, Hardware Encoding, VBR 1-pass 20/30.',
          'h264_nvenc', 'yuv420p', {'preset': 'p4', 'rc': 'vbr', 'profile': 'high'}, extra_global={'bf': 0}),
    # p5 without B-frames (like Premiere's HEVC HW export): 347 vs 312 fps, VMAF 97.74 vs
    # 97.71, PSNR-Y 52.70 vs 52.58 dB. p4 is faster still but loses a little (PSNR-Y 52.52).
    scene(2, 'HEVC NVENC 20 Mb/s', 'Benchmark: hevc_nvenc VBR 20/30 Mb/s, preset p5, no B-frames, Main. Compare with Premiere HEVC, Hardware Encoding, VBR 1-pass 20/30.',
          'hevc_nvenc', 'yuv420p', {'preset': 'p5', 'rc': 'vbr', 'profile': 'main'}, extra_global={'bf': 0}),
    scene(3, 'H.264 x264 20 Mb/s', 'Benchmark: libx264 medium, 20/30 Mb/s. Compare with Premiere H.264, Software Encoding, VBR 1-pass 20/30.',
          'libx264', 'yuv420p', {'preset': 'medium', 'profile': 'high'}),
    scene(4, 'FFV1 reference', 'Benchmark: lossless reference export for VMAF.', 'ffv1', 'yuv420p', {}, ffv1=True),
    # The 10-bit SDR comparison at matched settings that M5 left open (round 12 compared
    # Reflekt's YouTube preset, CQ 19 at p6, with Premiere's VBR 40 Mb/s). Same rate control
    # as Premiere's HEVC Hardware Encoding, Main10, VBR 1-pass 40/60, and b2's p5 without
    # B-frames. P010 from Premiere goes to NVENC unconverted (the chroma420deep hint).
    scene(5, 'HEVC NVENC 10-bit 40 Mb/s', 'Benchmark: hevc_nvenc VBR 40/60 Mb/s, preset p5, no B-frames, Main10 (p010le). Compare with Premiere HEVC, Hardware Encoding, Main10, VBR 1-pass 40/60.',
          'hevc_nvenc', 'p010le', {'preset': 'p5', 'rc': 'vbr', 'profile': 'main10'}, extra_global={'bf': 0}, rate=('40M', '60M', '80M')),
]
out = os.path.join(here, 'scenes')
os.makedirs(out, exist_ok=True)
for s in scenes:
    with open(os.path.join(out, 'bench-%s.json' % s['id'][-2:]), 'w', encoding='utf-8') as f:
        json.dump(s, f, indent=2, ensure_ascii=False)
print('\n'.join(s['name'] for s in scenes))
