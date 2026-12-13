# Copies exactly what a release ships from a build into build\stage\ (the
# installer's input): no tests, no debug symbols, no build leftovers.
#
#   scripts\stage-release.ps1 [-Build .\build] [-PluginPlaceholder]
# -PluginPlaceholder is for test builds without the Premiere SDK (GitHub's dry runs on pull
# requests): it stages a dummy Reflekt.prm so the installer still builds. Never release one.
param([string]$Build = "$PSScriptRoot\..\build", [switch]$PluginPlaceholder)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..").Path
$bin = (Resolve-Path "$Build\bin").Path
$stage = Join-Path (Resolve-Path $Build).Path 'stage'

$required = @('reflekt_core.dll', 'ReflektStudio.exe', 'ReflektTranscode.exe', 'reflekt-cli.exe', 'reflekt-encoder.exe', 'ffmpeg\rkcodec-62.dll')
if (-not $PluginPlaceholder) { $required = @('Reflekt.prm') + $required }
foreach ($f in $required) {
    if (-not (Test-Path "$bin\$f")) { throw "Missing $bin\$f — run build.cmd first." }
}
Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force "$stage\bin\ffmpeg", "$stage\plugin", "$stage\library", "$stage\licenses" | Out-Null

if ($PluginPlaceholder) {
    Write-Warning "Test build: staging a placeholder Reflekt.prm (no Premiere SDK). Never release this installer."
    Set-Content "$stage\plugin\Reflekt.prm" "placeholder: built without the Premiere SDK" -NoNewline
} else {
    Copy-Item "$bin\Reflekt.prm" "$stage\plugin"
}
Copy-Item "$bin\reflekt_core.dll", "$bin\ReflektStudio.exe", "$bin\ReflektTranscode.exe", "$bin\reflekt-cli.exe", "$bin\reflekt-encoder.exe" "$stage\bin"
Copy-Item "$bin\ffmpeg\*.dll" "$stage\bin\ffmpeg"
Copy-Item "$bin\Qt6*.dll", "$bin\dxcompiler.dll", "$bin\dxil.dll" "$stage\bin"
foreach ($d in 'qml', 'platforms', 'imageformats') { Copy-Item "$bin\$d" "$stage\bin" -Recurse }
Get-ChildItem "$stage\bin" -Recurse -Include *.pdb, *.ilk | Remove-Item -Force
Copy-Item "$root\library\*.json" "$stage\library"
Copy-Item "$root\LICENSE" "$stage\licenses\Reflekt-GPL-3.0.txt"
Copy-Item "$root\NOTICE.md" "$stage\licenses\NOTICE.md"
Copy-Item "$root\third_party\ffmpeg\LICENSE.txt" "$stage\licenses\FFmpeg.txt"
Copy-Item "$root\installer\licenses\LGPL-3.0.txt" "$stage\licenses\LGPL-3.0.txt"
Copy-Item "$root\third_party\nlohmann\LICENSE.MIT" "$stage\licenses\nlohmann-json-MIT.txt"

$size = (Get-ChildItem $stage -Recurse -File | Measure-Object Length -Sum).Sum
Write-Output ("Staged {0:N0} files, {1:N1} MB in {2}" -f (Get-ChildItem $stage -Recurse -File).Count, ($size / 1MB), $stage)
