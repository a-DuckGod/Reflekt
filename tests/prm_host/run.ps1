# Drives the real Reflekt.prm through reflekt-prm-harness (a mock Premiere host)
# and checks every output with ffprobe/ffmpeg. Usage: tests\prm_host\run.ps1 [-Build <build dir>]
param([string]$Build = "$PSScriptRoot\..\..\build")
$ErrorActionPreference = 'Stop'
$Build = (Resolve-Path $Build).Path
$bin = "$Build\bin"
$ff = (Resolve-Path "$PSScriptRoot\..\..\third_party\ffmpeg\bin").Path
$out = "$Build\prm-test-out"
Remove-Item -Recurse -Force $out -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force "$out\store\scenes" | Out-Null

# Private store with the harness scenes + the library preset; the core is the freshly built one.
Copy-Item "$PSScriptRoot\scenes\*.json" "$out\store\scenes\"
Copy-Item "$PSScriptRoot\..\..\library\*.json" "$out\store\scenes\"
Get-ChildItem "$out\store\scenes" | ForEach-Object {
    $j = Get-Content $_.FullName -Raw | ConvertFrom-Json
    Rename-Item $_.FullName "$($j.id).json"
}
$env:REFLEKT_STORE_DIR = "$out\store"
$env:REFLEKT_CORE_DIR = $bin

$failed = 0
function probe($file, $entries) { & "$ff\ffprobe.exe" -v error -count_frames -show_entries $entries -of compact $file 2>&1 }
function expect($cond, $what) {
    if ($cond) { Write-Host "  ok   $what" } else { Write-Host "  FAIL $what" -ForegroundColor Red; $script:failed++ }
}
function run($name, $scene, $file, [string[]]$extra) {
    Write-Host "== $name"
    $log = & "$bin\reflekt-prm-harness.exe" "$bin\Reflekt.prm" "$PSScriptRoot\scenes\$scene" "$out\$file" @extra 2>&1
    $code = $LASTEXITCODE
    $log | Where-Object { $_ -match 'FAIL|summary:|colour space:|export returned|extension:|render format:' } | ForEach-Object { Write-Host "  | $_" }
    expect ($code -eq 0) "harness selectors all passed"
    $script:lastLog = $log -join "`n"
    $script:lastFormat = ($log | Where-Object { $_ -match '^render format: (.*)$' } | ForEach-Object { $Matches[1] }) -join ''
    return "$out\$file"
}

# 1) push loop, 8-bit, stereo, markers -> chapters, bottom-up frames
$f = run "push / x264 / stereo / chapters" "x264.json" "push.mkv" @('--frames', '60')
$p = probe $f 'stream=codec_name,width,height,nb_read_frames,channel_layout:chapter=start_time:chapter_tags=title'
expect ($p -match 'codec_name=h264\|width=640\|height=360.*nb_read_frames=60') "60 H.264 frames at 640x360 (incl. a repeated frame)"
expect ($p -match 'codec_name=aac.*channel_layout=stereo') "AAC stereo"
expect ($lastFormat -eq 'YUV420 8u') "8-bit 4:2:0 scene renders Premiere's own planar 4:2:0 709 frames (got $lastFormat)"
expect (($p | Select-String 'chapter\|').Count -eq 2 -and ($p -match 'title=Intro') -and ($p -match 'title=Second')) "2 chapters from markers (Intro, Second)"
# Average colour of an 8x8 patch near the top, written to a file (PowerShell pipes mangle binary).
& "$ff\ffmpeg.exe" -v error -y -i $f -vf "crop=8:8:300:20,scale=1:1" -frames:v 1 -f rawvideo -pix_fmt rgb24 "$out\top.rgb"
$rgb = [IO.File]::ReadAllBytes("$out\top.rgb")
expect ($rgb[0] -gt 200 -and $rgb[2] -lt 40) "picture not upside down (top of frame is red: $($rgb -join ','))"
# The out-of-gamut green patch (Y/U/V 145/54/34) must keep its values: no RGB clipping.
function patch_yuv($file) {
    & "$ff\ffmpeg.exe" -v error -y -i $file -vf "crop=32:32:36:216,format=yuv444p,scale=1:1:flags=area" -frames:v 1 -f rawvideo -pix_fmt yuv444p "$out\patch.yuv"
    return [IO.File]::ReadAllBytes("$out\patch.yuv")
}
$yuv = patch_yuv $f
expect ([math]::Abs($yuv[0] - 145) -le 2 -and [math]::Abs($yuv[1] - 54) -le 2 -and [math]::Abs($yuv[2] - 34) -le 2) "out-of-gamut colour kept exactly (Y/U/V $($yuv -join '/'), source 145/54/34)"

# 1a) VUYA: forced, after the host refuses 4:2:0, and for a 4:4:4 output (4:2:0 frames would lose chroma)
$env:REFLEKT_PR_VUYA = '1'
$f = run "push / VUYA forced (REFLEKT_PR_VUYA=1)" "x264.json" "vuya.mkv" @('--frames', '30')
Remove-Item Env:REFLEKT_PR_VUYA
expect ($lastFormat -eq 'VUYA 8u') "REFLEKT_PR_VUYA=1 renders VUYA (got $lastFormat)"
$yuv = patch_yuv $f
expect ([math]::Abs($yuv[0] - 145) -le 2 -and [math]::Abs($yuv[1] - 54) -le 2 -and [math]::Abs($yuv[2] - 34) -le 2) "VUYA path keeps the out-of-gamut colour (Y/U/V $($yuv -join '/'))"
$f = run "push / host refuses 4:2:0" "x264.json" "refuse-420.mkv" @('--frames', '30', '--refuse-420')
expect ($lastFormat -eq 'VUYA 8u' -and ((probe $f 'stream=nb_read_frames') -match 'nb_read_frames=30')) "retried with VUYA, 30 frames (got $lastFormat)"
$f = run "push / 4:4:4 output" "x264-444.json" "x264-444.mkv" @('--frames', '20')
expect ($lastFormat -eq 'VUYA 8u') "4:4:4 output keeps full-chroma VUYA frames (got $lastFormat)"
expect ((probe $f 'stream=pix_fmt,nb_read_frames') -match 'pix_fmt=yuv444p.*nb_read_frames=20') "H.264 4:4:4, 20 frames"

# 1c) audio is fetched a quarter second per call; a host that refuses big calls (and moves its
# position anyway) must still give the same audio, sample for sample.
function audio_md5($file) { (& "$ff\ffmpeg.exe" -v error -i $file -map 0:a -f md5 - 2>&1) -join '' }
$f = run "audio / quarter-second calls" "x264.json" "audio-big.mkv" @('--frames', '90')
$ref = audio_md5 $f
$env:REFLEKT_PR_SMALL_AUDIO = '1'
$f = run "audio / one frame per call (REFLEKT_PR_SMALL_AUDIO=1)" "x264.json" "audio-small.mkv" @('--frames', '90')
Remove-Item Env:REFLEKT_PR_SMALL_AUDIO
expect ((audio_md5 $f) -eq $ref) "same audio as quarter-second calls ($ref)"
$f = run "audio / host refuses big calls" "x264.json" "audio-refused.mkv" @('--frames', '90', '--max-audio', '2000')
expect ((audio_md5 $f) -eq $ref) "same audio after falling back and resyncing"

# 1d) push mode fetches audio on its own thread (Premiere's audio render is slow per call);
# REFLEKT_PR_SERIAL_AUDIO=1 fetches it inside the push loop. A failure on the audio thread
# finishes the audio after the video, rewound and resynced; Cancel still works.
function newest_log { Get-Content (Get-ChildItem "$out\store\logs" | Sort-Object LastWriteTime | Select-Object -Last 1).FullName -Raw }
$f = run "audio / own thread, slow host audio" "x264.json" "audio-thread.mkv" @('--frames', '90', '--audio-latency', '20')
expect ((audio_md5 $f) -eq $ref -and ($lastLog -match 'audio fetched on 1 thread') -and ((newest_log) -match 'audio on its own thread')) "same audio, fetched on the audio thread"
$env:REFLEKT_PR_SERIAL_AUDIO = '1'
$f = run "audio / serial (REFLEKT_PR_SERIAL_AUDIO=1)" "x264.json" "audio-serial.mkv" @('--frames', '90', '--audio-latency', '20')
Remove-Item Env:REFLEKT_PR_SERIAL_AUDIO
expect ((audio_md5 $f) -eq $ref -and -not ((newest_log) -match 'audio on its own thread')) "same audio, fetched in the push loop"
# With one frame per call a failure can't be a refused big call, so the thread gives up.
$env:REFLEKT_PR_SMALL_AUDIO = '1'
$f = run "audio / fails once on the audio thread" "x264.json" "audio-thread-fail.mkv" @('--frames', '90', '--audio-fail-at', '30000')
Remove-Item Env:REFLEKT_PR_SMALL_AUDIO
expect ((audio_md5 $f) -eq $ref -and ((newest_log) -match 'fetching audio alongside the video failed')) "same audio after finishing it serially"
$f = run "audio / big call refused on the audio thread" "x264.json" "audio-thread-refused.mkv" @('--frames', '90', '--audio-fail-at', '30000')
expect ((audio_md5 $f) -eq $ref -and ((newest_log) -match 'refused an audio blip')) "same audio after dropping to small calls on the thread"
$f = run "audio / cancel while the audio thread waits" "x264.json" "audio-cancel.mkv" @('--frames', '300', '--cancel-after', '40', '--audio-latency', '30')
expect (-not (Test-Path $f)) "cancelled, partial file deleted"
# 1d2) multi-track: an 8-channel Multichannel master split into the scene's host tracks.
# The harness's channel c carries a 220*(c+1) Hz tone, so each stream's channels show which
# master channels reached it: track 1 = channels 3-4 = 660 and 880 Hz.
function tone_hz($file, $stream, $channel) {
    # Strongest frequency in one channel: count zero crossings over a second of samples.
    $raw = "$out\tone.f32"
    & "$ff\ffmpeg.exe" -v error -y -i $file -map "0:a:$stream" -af "pan=mono|c0=c$channel" -t 1 -f f32le -c:a pcm_f32le $raw 2>&1 | Out-Null
    $b = [IO.File]::ReadAllBytes($raw)
    $n = [int]($b.Length / 4); $cross = 0; $prev = 0.0
    for ($i = 0; $i -lt $n; $i++) { $v = [BitConverter]::ToSingle($b, $i * 4); if (($prev -lt 0) -ne ($v -lt 0)) { $cross++ }; $prev = $v }
    return [math]::Round($cross / 2 / ($n / 48000.0) / 10) * 10
}
$f = run "multi-track / 8-channel master -> mix + tracks 0, 1, 3" "multitrack.json" "multitrack.mkv" @('--frames', '60', '--master', '8')
$p = probe $f 'stream=codec_type,channels'
expect (($p | Where-Object { $_ -match 'codec_type=audio' }).Count -eq 4) "four audio streams ($(($p | Where-Object { $_ -match 'audio' }) -join '; '))"
expect ((newest_log) -match '8-channel master split into 4 tracks') "the log names the split"
expect ((tone_hz $f 1 0) -eq 220 -and (tone_hz $f 1 1) -eq 440) "track 0 = master channels 1-2 (220/440 Hz)"
expect ((tone_hz $f 2 0) -eq 660 -and (tone_hz $f 2 1) -eq 880) "track 1 = master channels 3-4 (660/880 Hz)"
expect ((tone_hz $f 3 0) -eq 1540 -and (tone_hz $f 3 1) -eq 1760) "track 3 = master channels 7-8 (1540/1760 Hz)"
$f = run "multi-track / stereo master: track 0 is the mix, track 1 has no channels" "multitrack.json" "multitrack-stereo.mkv" @('--frames', '30')
$p = probe $f 'stream=codec_type,channels'
expect (($p | Where-Object { $_ -match 'codec_type=audio' }).Count -eq 2) "mix + track 0 only"
expect ((newest_log) -match 'no master channels for track') "the log names the missing tracks"
$env:REFLEKT_PR_OUT_OF_PROCESS = '1'
$f = run "multi-track / out of process asked: stays in the host" "multitrack.json" "multitrack-oop.mkv" @('--frames', '30', '--master', '8')
Remove-Item Env:REFLEKT_PR_OUT_OF_PROCESS
expect ((newest_log) -match 'encoding inside the host') "the export ran inside the host"

# 1d3) a mix-only scene from a Multichannel master folds every channel into the stereo mix
# (Premiere's own stereo would be master channels 1-2 alone). Left = channels 1, 3, 5 (220,
# 660, 1100 Hz), right = 2, 4, 6 (440, 880, 1320 Hz). A muted track's channels arrive silent.
function band_db($file, $channel, $hz) {
    # Level of one frequency in one channel of the first audio stream, in dB. Three narrow
    # band-pass stages keep a neighbouring tone (1100 Hz next to 1320 Hz) about 60 dB down.
    $bp = "bandpass=f=${hz}:width_type=q:w=30"
    $o = & "$ff\ffmpeg.exe" -v info -i $file -map 0:a:0 -af "pan=mono|c0=c$channel,$bp,$bp,$bp,volumedetect" -f null - 2>&1
    $m = ($o | Select-String 'mean_volume: (-?[\d.]+) dB' | Select-Object -Last 1)
    if ($m) { return [double]$m.Matches[0].Groups[1].Value } else { return -999 }
}
$f = run "fold / mix-only scene, 6-channel master" "audio.json" "fold6.mkv" @('--frames', '30', '--master', '6')
expect ((newest_log) -match '6-channel master folded into the stereo mix') "the log names the fold"
expect (((probe $f 'stream=codec_type,channels') | Where-Object { $_ -match 'codec_type=audio' }) -match 'channels=2') "one stereo audio stream"
expect ((band_db $f 0 1100) -gt -40 -and (band_db $f 1 1320) -gt -40) "channels 5 and 6 reach the mix"
expect ((band_db $f 0 1320) -lt -50) "right-side channels stay out of the left"
$f = run "fold / channels 3-4 silent (a muted track)" "audio.json" "fold6-muted.mkv" @('--frames', '30', '--master', '6', '--silent', '3,4')
expect ((band_db $f 0 660) -lt -50 -and (band_db $f 0 1100) -gt -40) "the muted pair adds nothing, the rest is there"
$f = run "fold / stereo master is left to Premiere" "audio.json" "fold2.mkv" @('--frames', '30')
expect (-not ((newest_log) -match 'folded into')) "no fold from a stereo master"

# 1e) the audio thread keeps pace with the video. Here the host's audio is instant and the
# video isn't: unpaced, all 20 s of audio would be fetched before the first second of video,
# and the muxer (which holds back at most 10 s of one stream) would write audio seconds
# away from its video.
function av_distance($file) {  # worst gap in seconds between an audio packet and the video packet written before it
    $lastV = $null; $worst = 0.0
    & "$ff\ffprobe.exe" -v error -show_entries packet=stream_index,pts_time,pos -of csv=p=0 $file | ForEach-Object {
        $a = $_.Split(',')
        if ($a.Count -ge 3 -and $a[1] -ne 'N/A' -and $a[2] -ne 'N/A') { [pscustomobject]@{ s = [int]$a[0]; t = [double]$a[1]; pos = [long]$a[2] } }
    } | Sort-Object pos | ForEach-Object {
        if ($_.s -eq 0) { $lastV = $_.t } elseif ($null -ne $lastV) { $worst = [math]::Max($worst, [math]::Abs($_.t - $lastV)) }
    }
    return $worst
}
$f = run "audio / paced to the video" "x264.json" "audio-paced.mkv" @('--frames', '1200', '--fps', '60')
$gap = av_distance $f
expect ($gap -lt 3) "audio stays within 3 s of its video in the file (worst $([math]::Round($gap, 2)) s)"
expect ((probe $f 'stream=nb_read_frames') -match 'nb_read_frames=1200') "1200 frames"

# 1b) fallbacks to 8-bit BGRA: forced, refused by the host, or another format delivered
$env:REFLEKT_PR_RGB = '1'
$f = run "push / BGRA forced (REFLEKT_PR_RGB=1)" "x264.json" "rgb.mkv" @('--frames', '30')
Remove-Item Env:REFLEKT_PR_RGB
expect ($lastFormat -eq 'BGRA 8u') "REFLEKT_PR_RGB=1 renders BGRA (got $lastFormat)"
$yuv = patch_yuv $f
expect ([math]::Abs($yuv[2] - 34) -gt 4) "BGRA path clips that colour, as expected (Y/U/V $($yuv -join '/'))"
$f = run "push / host refuses VUYA" "x264.json" "refuse-vuya.mkv" @('--frames', '30', '--refuse-vuya')
expect ($lastFormat -eq 'BGRA 8u' -and ((probe $f 'stream=nb_read_frames') -match 'nb_read_frames=30')) "retried with BGRA, 30 frames (got $lastFormat)"
$f = run "push / host delivers BGRA" "x264.json" "deliver-bgra.mkv" @('--frames', '30', '--deliver-bgra')
expect ((probe $f 'stream=nb_read_frames') -match 'nb_read_frames=30') "retried after an unexpected format, 30 frames"

# 2) colour-managed pull renderer, 32-bit float frames
$f = run "pull / x264 / max render quality" "x264.json" "pull.mkv" @('--frames', '30', '--pull', '--deep')
$p = probe $f 'stream=codec_name,nb_read_frames'
expect ($p -match 'codec_name=h264.*nb_read_frames=30') "30 frames through the pull renderer"

# 2b) 10-bit SDR scene -> P010 frames (Premiere's own YUV, nothing clipped to RGB); float VUYA as the fallback
$f = run "push / x265 10-bit SDR" "sdr10.json" "sdr10.mkv" @('--frames', '20')
expect ($lastFormat -eq 'P010 10u') "10-bit SDR renders P010 frames (got $lastFormat)"
$p = probe $f 'stream=codec_name,pix_fmt,nb_read_frames,color_transfer'
expect ($p -match 'codec_name=hevc.*pix_fmt=yuv420p10le.*color_transfer=bt709.*nb_read_frames=20') "HEVC 10-bit BT.709, 20 frames"
& "$ff\ffmpeg.exe" -v error -y -i $f -vf "crop=8:8:300:20,scale=1:1" -frames:v 1 -f rawvideo -pix_fmt rgb24 "$out\top16.rgb"
$rgb = [IO.File]::ReadAllBytes("$out\top16.rgb")
expect ($rgb[0] -gt 200 -and $rgb[2] -lt 40) "P010 frames: right way up and right colour ($($rgb -join ','))"
$yuv = patch_yuv $f
expect ([math]::Abs($yuv[0] - 145) -le 2 -and [math]::Abs($yuv[1] - 54) -le 2 -and [math]::Abs($yuv[2] - 34) -le 2) "10-bit keeps the out-of-gamut colour (Y/U/V $($yuv -join '/'))"
$f = run "push / 10-bit SDR, host refuses P010" "sdr10.json" "sdr10-refuse420.mkv" @('--frames', '20', '--refuse-420')
expect ($lastFormat -eq 'VUYA 32f' -and ((probe $f 'stream=nb_read_frames') -match 'nb_read_frames=20')) "retried with float VUYA, 20 frames (got $lastFormat)"
$yuv = patch_yuv $f
expect ([math]::Abs($yuv[0] - 145) -le 2 -and [math]::Abs($yuv[1] - 54) -le 2 -and [math]::Abs($yuv[2] - 34) -le 2) "float VUYA keeps the out-of-gamut colour (Y/U/V $($yuv -join '/'))"
$f = run "push / 10-bit SDR, host refuses VUYA" "sdr10.json" "sdr10-refuse.mkv" @('--frames', '20', '--refuse-vuya')
expect ($lastFormat -eq 'BGRA 16u' -and ((probe $f 'stream=nb_read_frames') -match 'nb_read_frames=20')) "retried with 16-bit BGRA, 20 frames (got $lastFormat)"
$env:REFLEKT_PR_RGB = '1'
$f = run "push / 10-bit SDR, BGRA forced" "sdr10.json" "sdr10-rgb.mkv" @('--frames', '20')
Remove-Item Env:REFLEKT_PR_RGB
expect ($lastFormat -eq 'BGRA 16u') "REFLEKT_PR_RGB=1 renders 16-bit BGRA for 10-bit SDR (got $lastFormat)"

# 3) HDR10 scene -> pull path, BT.2100 PQ request, PQ/BT.2020 tags in the file
$f = run "HDR10 / x265" "hdr.json" "hdr.mkv" @('--frames', '20')
$p = probe $f 'stream=codec_name,pix_fmt,color_transfer,color_primaries,color_space'
expect ($p -match 'codec_name=hevc.*pix_fmt=yuv420p10le.*color_space=bt2020nc.*color_transfer=smpte2084.*color_primaries=bt2020') "HEVC 10-bit tagged BT.2020 / PQ"
expect ($lastFormat -eq 'BGRA 16u') "HDR renders 16-bit frames (got $lastFormat)"
expect ((probe $f 'stream=nb_read_frames') -match 'nb_read_frames=20') "20 frames"
# 3b) REFLEKT_PR_HDR16=0 asks for float frames, the default before December 2026. Same tags,
# and the picture matches the 16-bit one to well under one 10-bit code value on average; a
# host that refuses 16-bit gets float frames instead.
$hdr16 = run "HDR10 lossless / 16-bit frames" "hdr-ffv1.json" "hdr-ffv1-16.mkv" @('--frames', '10')
$env:REFLEKT_PR_HDR16 = '0'
$ref = run "HDR10 lossless / float frames (REFLEKT_PR_HDR16=0)" "hdr-ffv1.json" "hdr-ffv1-float.mkv" @('--frames', '10')
expect ($lastFormat -eq 'BGRA 32f') "REFLEKT_PR_HDR16=0 renders float frames (got $lastFormat)"
$f = run "HDR10 / float frames (REFLEKT_PR_HDR16=0)" "hdr.json" "hdr-float.mkv" @('--frames', '20')
Remove-Item Env:REFLEKT_PR_HDR16
expect ((probe $f 'stream=pix_fmt,color_transfer,color_primaries,color_space,nb_read_frames') -match 'pix_fmt=yuv420p10le.*color_space=bt2020nc.*color_transfer=smpte2084.*color_primaries=bt2020.*nb_read_frames=20') "same 10-bit BT.2020 / PQ file from float frames, 20 frames"
# Luma comes out identical. Chroma differs only at one-pixel edges of the test picture (its
# moving stripe, the patch's border), where swscale's 4:2:0 filter rings a few code values
# differently for 16-bit than for float input: under 1% of the chroma samples.
$line = (& "$ff\ffmpeg.exe" -hide_banner -i $hdr16 -i $ref -lavfi "[0:v][1:v]psnr" -f null - 2>&1 | Select-String 'PSNR y:') | Select-Object -Last 1
$py = if ("$line" -match 'y:([\d.]+|inf)') { $Matches[1] } else { '0' }
$pa = if ("$line" -match 'average:([\d.]+|inf)') { $Matches[1] } else { '0' }
expect ($py -eq 'inf' -and ($pa -eq 'inf' -or [double]$pa -gt 50)) "16-bit and float frames, compared losslessly: identical luma (PSNR $py), chroma apart only at one-pixel edges (average $pa dB)"
$f = run "HDR10 / host refuses 16-bit" "hdr.json" "hdr16-refused.mkv" @('--frames', '20', '--refuse-16u-pull')
expect ($lastFormat -eq 'BGRA 32f' -and ((probe $f 'stream=nb_read_frames') -match 'nb_read_frames=20') -and ((newest_log) -match 'refused 16-bit HDR frames')) "fell back to float frames, 20 frames (got $lastFormat)"

# 4) 5.1 audio
$f = run "5.1 audio" "x264.json" "surround.mkv" @('--frames', '30', '--audio', '5.1')
expect ((probe $f 'stream=channel_layout') -match 'channel_layout=5.1') "5.1 layout"

# 5) audio-only export
$f = run "audio only" "audio.json" "audio-only.mkv" @('--frames', '50', '--video', 'none')
$p = probe $f 'stream=codec_type,codec_name:format=duration'
expect (($p -match 'codec_name=flac') -and -not ($p -match 'codec_type=video')) "FLAC only, no video stream"

# Cancel seen only by GetAudio (the progress call never reports it): the export must stop
# instead of asking for the same audio forever.
$f = run "audio only / cancel seen by GetAudio" "audio.json" "audio-only-cancel.mkv" @('--frames', '50', '--video', 'none', '--audio-abort-at', '24000')
expect (-not (Test-Path $f)) "cancelled, partial file deleted"

# 6) user cancel -> Abort returned, partial file removed
$f = run "cancel" "x264.json" "cancelled.mkv" @('--frames', '300', '--cancel-after', '40')
expect (-not (Test-Path $f)) "partial file deleted"

# 7) no frame rate from the host (a broken preset): refused with a reason, not a divide-by-zero crash
$f = run "no frame rate" "x264.json" "no-fps.mkv" @('--frames', '10', '--zero-fps-param', '--expect-error', 'frame rate')
expect (-not (Test-Path $f)) "nothing written"

# 8) REFLEKT_PR_OUT_OF_PROCESS=1: the export runs in reflekt-encoder.exe. Same file as inside the
# host; Cancel still removes the partial file; and when the encoder process dies mid-export (a
# crash in FFmpeg or a driver), the host gets an error message instead of going down with it.
function video_md5($file) { (& "$ff\ffmpeg.exe" -v error -i $file -map 0:v -f md5 - 2>&1) -join '' }
function encoders { @(Get-Process reflekt-encoder -ErrorAction SilentlyContinue).Count }
$f = run "in-process reference" "x264.json" "inproc.mkv" @('--frames', '120')
$refVideo = video_md5 $f; $refAudio = audio_md5 $f
$env:REFLEKT_PR_OUT_OF_PROCESS = '1'
$f = run "out of process / push, audio on its own thread" "x264.json" "remote.mkv" @('--frames', '120')
expect ((video_md5 $f) -eq $refVideo -and (audio_md5 $f) -eq $refAudio -and ((newest_log) + (Get-ChildItem "$out\store\logs" | Sort-Object LastWriteTime | Select-Object -Last 2 | Get-Content -Raw) -match 'encoding in a separate process')) "same video and audio as inside the host, encoded in reflekt-encoder.exe"
$f = run "out of process / colour-managed pull (HDR)" "hdr.json" "remote-hdr.mkv" @('--frames', '20')
expect ((probe $f 'stream=color_transfer,nb_read_frames') -match 'color_transfer=smpte2084.*nb_read_frames=20') "HDR10 through the encoder process, 20 frames"
$f = run "out of process / cancel" "x264.json" "remote-cancel.mkv" @('--frames', '300', '--cancel-after', '40')
expect (-not (Test-Path $f)) "cancelled, partial file deleted"
$f = run "out of process / scene refused" "x264.json" "remote-nofps.mkv" @('--frames', '10', '--zero-fps-param', '--expect-error', 'frame rate')
expect (-not (Test-Path $f)) "a refused export writes nothing"
Start-Sleep -Milliseconds 300
expect ((encoders) -eq 0) "no encoder process left behind"
# Kill only this harness's encoder, after it is writing its stage. Existing output
# bytes are recent enough to catch the old timestamp-based deletion heuristic.
$f = "$out\remote-killed.mkv"
$prior = [byte[]](0x4f, 0x4c, 0x44, 0x21)
[IO.File]::WriteAllBytes($f, $prior)
$crashStore = "$out\crash-store"
New-Item -ItemType Directory "$crashStore\scenes" | Out-Null
Copy-Item "$out\store\scenes\*.json" "$crashStore\scenes\"
$env:REFLEKT_STORE_DIR = $crashStore
Write-Host "== out of process / encoder process killed mid-export"
$h = Start-Process -PassThru -WindowStyle Hidden -FilePath "$bin\reflekt-prm-harness.exe" -RedirectStandardOutput "$out\killed.out" -RedirectStandardError "$out\killed.err" `
    -ArgumentList "`"$bin\Reflekt.prm`"", "`"$PSScriptRoot\scenes\x264.json`"", "`"$f`"", '--frames', '100000', '--size', '1280x720', '--expect-error', '"encoder process stopped"'
$deadline = (Get-Date).AddSeconds(15)
$child = $null
$stage = $null
while (!$h.HasExited -and (Get-Date) -lt $deadline) {
    $stage = Get-ChildItem -LiteralPath $out -Directory -Filter '.reflekt-*.partial' |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'remote-killed.mkv') } | Select-Object -First 1
    if ($stage) {
        $logs = Get-ChildItem -LiteralPath "$crashStore\logs" -Filter 'reflekt_prm_harness-*.log' -ErrorAction SilentlyContinue
        $worker = $logs | Select-String -Pattern 'encoding in a separate process \(reflekt-encoder.exe, pid ([0-9]+)\)' | Select-Object -First 1
        if ($worker) {
            $child = Get-Process -Id ([int]$worker.Matches[0].Groups[1].Value) -ErrorAction SilentlyContinue
            if ($child -and $child.Path -eq "$bin\reflekt-encoder.exe" -and $child.StartTime -ge $h.StartTime) { break }
            $child = $null
        }
    }
    Start-Sleep -Milliseconds 50
}
$wasEncoding = $null -ne $stage -and $null -ne $child -and -not $h.HasExited
if ($wasEncoding) { $child.Kill() }
$exited = $h.WaitForExit(30000)
if (-not $exited) { $h.Kill() }
$text = (Get-Content "$out\killed.out", "$out\killed.err" -ErrorAction SilentlyContinue) -join "`n"
expect $wasEncoding "the owned encoder was staging a private file when it was killed"
expect ($exited -and $h.ExitCode -eq 0 -and $text -match 'encoder process stopped unexpectedly') "the host survived and was told why (harness exit $($h.ExitCode))"
expect ((Test-Path -LiteralPath $f) -and (([IO.File]::ReadAllBytes($f) -join ',') -eq ($prior -join ','))) "the previous output survived unchanged"
# The interrupted process cannot clean its own stage on a hard kill. Preserve it in this
# scratch fixture; the host must not search for and remove stages it does not own.
$env:REFLEKT_STORE_DIR = "$out\store"
Remove-Item Env:REFLEKT_PR_OUT_OF_PROCESS

Write-Host ""
if ($failed) { Write-Host "$failed check(s) failed" -ForegroundColor Red; exit 1 } else { Write-Host "all plug-in harness checks passed" -ForegroundColor Green }
