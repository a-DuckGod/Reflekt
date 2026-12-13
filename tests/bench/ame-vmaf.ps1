# M5: score the Premiere/AME benchmark outputs (P1-P3 Premiere's own encoders, R1-R3
# Reflekt) against R4, Reflekt's FFV1 render of the same sequence.
# Both sides get the same BT.709 tags first: Premiere leaves some outputs untagged, and
# a tag mismatch makes ffmpeg convert one side's matrix and score identical pixels low.
# Both sides are also renumbered by frame index: R4.mkv has millisecond timestamps
# (0, 17, 33 ms...) and the MP4s exact 1/60 s ones, and libvmaf pairs frames by timestamp,
# so without this most frames were scored against the previous reference frame (VMAF ~86
# even for a QP 12 encode, instead of ~98).
# -Files picks other outputs, e.g. -Files P5,R5 for the 10-bit comparison (bench-b5).
param([string]$Dir = "$env:USERPROFILE\Videos\reflekt-bench", [string[]]$Files = @('P1', 'P2', 'P3', 'R1', 'R2', 'R3'))
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$ff = "$root\third_party\ffmpeg\bin\ffmpeg.exe"
$tag = 'setparams=colorspace=bt709:color_trc=bt709:color_primaries=bt709:range=tv'
$threads = [Environment]::ProcessorCount
$rows = @('| File | Encoder | Size MB | Mb/s | VMAF mean | VMAF 1% low | PSNR-Y |', '|---|---|---|---|---|---|---|')
foreach ($f in $Files) {
    $dist = Join-Path $Dir "$f.mp4"
    $log = Join-Path $Dir "$f-vmaf.json"
    $graph = "[0:v]setpts=N/(60*TB),$tag[d];[1:v]setpts=N/(60*TB),$tag[r];[d][r]libvmaf=log_fmt=json:log_path='$($log -replace '\\','/' -replace ':','\:')':n_threads=${threads}:feature=name=psnr"
    & $ff -v error -i $dist -i (Join-Path $Dir 'R4.mkv') -filter_complex $graph -f null - 2>&1 | Out-Host
    $j = Get-Content $log -Raw | ConvertFrom-Json
    $scores = $j.frames | ForEach-Object { $_.metrics.vmaf } | Sort-Object
    $low = ($scores | Select-Object -First ([math]::Max(1, [int]($scores.Count / 100))) | Measure-Object -Average).Average
    $psnr = $j.pooled_metrics.psnr_y.mean
    $codec = & "$root\third_party\ffmpeg\bin\ffprobe.exe" -v error -select_streams v:0 -show_entries stream=codec_name,profile -of csv=p=0 $dist
    $bytes = (Get-Item $dist).Length
    $rows += "| $f | $codec | {0:N1} | {1:N2} | {2:N2} | {3:N2} | {4:N2} |" -f ($bytes / 1MB), ($bytes * 8 / 60 / 1e6), $j.pooled_metrics.vmaf.mean, $low, $psnr
}
$rows | Set-Content "$root\build\bench\ame-vmaf.md" -Encoding utf8
$rows
