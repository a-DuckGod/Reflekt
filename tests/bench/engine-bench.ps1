# M5 engine benchmark: Reflekt's pipeline vs the ffmpeg command line, same source file,
# same encoder settings. Shows Reflekt's own overhead (decode -> filter graph -> encoder ->
# muxer plumbing, threads, queues). Writes a Markdown table to build\bench\engine.md.
#   tests\bench\engine-bench.ps1 [-Seconds 30] [-Runs 2]
param([int]$Seconds = 30, [int]$Runs = 2, [string]$Build = "$PSScriptRoot\..\..\build")
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$Build = (Resolve-Path $Build).Path
$cli = "$Build\bin\reflekt-cli.exe"
$ff = "$root\third_party\ffmpeg\bin\ffmpeg.exe"
$out = "$Build\bench"
New-Item -ItemType Directory -Force $out | Out-Null

$src = "$out\source-1080p60-prores.mov"
if (-not (Test-Path $src)) {
    Write-Output "making the source ($Seconds s 1080p60 ProRes 422 HQ, 10-bit, with grain)…"
    & $ff -v error -y -f lavfi -i "testsrc2=size=1920x1080:rate=60,noise=alls=12:allf=t+u" -f lavfi -i "sine=frequency=440:sample_rate=48000" `
        -t $Seconds -map 0:v -map 1:a -c:v prores_ks -profile:v 3 -pix_fmt yuv422p10le -c:a pcm_s24le $src
}

$cases = @(
    @{ id = 'h264_nvenc'; scene = 'bench-b1.json'; ext = 'mp4'; v = '-c:v h264_nvenc -preset p4 -bf 0 -rc vbr -profile:v high -b:v 20M -maxrate 30M -bufsize 40M -g 60 -pix_fmt yuv420p' },
    @{ id = 'hevc_nvenc'; scene = 'bench-b2.json'; ext = 'mp4'; v = '-c:v hevc_nvenc -preset p5 -bf 0 -rc vbr -profile:v main -b:v 20M -maxrate 30M -bufsize 40M -g 60 -pix_fmt yuv420p' },
    @{ id = 'libx264';    scene = 'bench-b3.json'; ext = 'mp4'; v = '-c:v libx264 -preset medium -profile:v high -b:v 20M -maxrate 30M -bufsize 40M -g 60 -pix_fmt yuv420p' }
)
$a = '-c:a aac -b:a 320k -ar 48000 -ac 2'

function Time([scriptblock]$b) { $t = [Diagnostics.Stopwatch]::StartNew(); & $b | Out-Null; $t.Stop(); $t.Elapsed.TotalSeconds }
function Vmaf($file) {
    # Same colour labels on both inputs: Reflekt tags its output BT.709 (as the scene says),
    # the generated source is untagged, and FFmpeg would otherwise convert one side's matrix
    # (BT.709 <-> its BT.601 default) before comparing, which wrecks the score (56 instead of 97)
    # although the pixels are identical to ffmpeg's own encode.
    $tags = 'setparams=colorspace=bt709:color_trc=bt709:color_primaries=bt709:range=tv'
    $o = & $ff -hide_banner -i $file -i $src -lavfi "[0:v]setpts=PTS-STARTPTS,$tags[d];[1:v]setpts=PTS-STARTPTS,$tags,format=yuv420p[r];[d][r]libvmaf=n_threads=8" -f null - 2>&1 | Select-String 'VMAF score'
    if ($o) { [double]($o.ToString() -replace '.*VMAF score: ', '') } else { -1 }
}

$rows = @()
foreach ($c in $cases) {
    $rk = "$out\reflekt-$($c.id).$($c.ext)"; $fm = "$out\ffmpeg-$($c.id).$($c.ext)"
    $tr = @(); $tf = @()
    for ($i = 0; $i -lt $Runs; $i++) {
        Remove-Item $rk, $fm -ErrorAction SilentlyContinue
        $tr += Time { & $cli transcode "$PSScriptRoot\scenes\$($c.scene)" -i $src -o $rk 2>$null }
        $tf += Time { & $ff -v error -y -i $src $c.v.Split(' ') $a.Split(' ') $fm }
    }
    $frames = $Seconds * 60
    $bestR = ($tr | Measure-Object -Minimum).Minimum; $bestF = ($tf | Measure-Object -Minimum).Minimum
    $row = [pscustomobject]@{
        Encoder = $c.id
        ReflektFps = [math]::Round($frames / $bestR, 1); FfmpegFps = [math]::Round($frames / $bestF, 1)
        Ratio = [math]::Round($bestF / $bestR, 3)
        ReflektMB = [math]::Round((Get-Item $rk).Length / 1MB, 1); FfmpegMB = [math]::Round((Get-Item $fm).Length / 1MB, 1)
        ReflektVmaf = [math]::Round((Vmaf $rk), 2); FfmpegVmaf = [math]::Round((Vmaf $fm), 2)
    }
    $row | Format-List | Out-String | Write-Output
    $rows += $row
}

$md = @("| Encoder | Reflekt fps | ffmpeg CLI fps | Reflekt ÷ ffmpeg speed | Reflekt MB | ffmpeg MB | Reflekt VMAF | ffmpeg VMAF |", "|---|---|---|---|---|---|---|---|")
foreach ($r in $rows) { $md += "| $($r.Encoder) | $($r.ReflektFps) | $($r.FfmpegFps) | $($r.Ratio) | $($r.ReflektMB) | $($r.FfmpegMB) | $($r.ReflektVmaf) | $($r.FfmpegVmaf) |" }
$md | Set-Content "$out\engine.md" -Encoding utf8
$md
