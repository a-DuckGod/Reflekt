# Makes a private copy of an FFmpeg shared build whose DLLs cannot collide with
# any other FFmpeg loaded into the same process (another Premiere plug-in, an
# FFmpeg folder on PATH, ...).
#
# Windows binds a DLL's imports by *module name*: if some other plug-in already
# loaded "avutil-60.dll", our "avcodec-62.dll" gets that one, whatever folder we
# loaded it from. So we rename every DLL to a unique name of the SAME length
# ("avutil-60.dll" -> "rkutil-60.dll") and patch the import/export name strings
# inside the binaries. Same length means no PE layout changes. These BtbN builds
# are unsigned, so no signature is invalidated.
#
#   rename-ffmpeg.ps1 -Source <ffmpeg\bin> -Dest <out dir>
param([Parameter(Mandatory)][string]$Source, [Parameter(Mandatory)][string]$Dest)
$ErrorActionPreference = 'Stop'

$roles = [ordered]@{ avutil = 'rkutil'; swresample = 'rkresample'; swscale = 'rkscale'; avcodec = 'rkcodec'; avformat = 'rkformat'; avfilter = 'rkfilter' }
$map = [ordered]@{}
foreach ($r in $roles.Keys) {
    $dll = Get-ChildItem $Source -Filter "$r-*.dll" | Select-Object -First 1
    if (-not $dll) { throw "$r-*.dll not found in $Source" }
    $new = $dll.Name -replace "^$r-", "$($roles[$r])-"
    if ($new.Length -ne $dll.Name.Length) { throw "rename must keep the length: $($dll.Name) -> $new" }
    $map[$dll.Name] = $new
}

New-Item -ItemType Directory -Force $Dest | Out-Null
$latin1 = [Text.Encoding]::Latin1
foreach ($old in $map.Keys) {
    $text = $latin1.GetString([IO.File]::ReadAllBytes((Join-Path $Source $old)))
    foreach ($k in $map.Keys) { $text = $text.Replace($k, $map[$k]) }
    foreach ($k in $map.Keys) {
        if ($text.IndexOf($k, [StringComparison]::OrdinalIgnoreCase) -ge 0) { throw "$old still references $k after patching" }
    }
    [IO.File]::WriteAllBytes((Join-Path $Dest $map[$old]), $latin1.GetBytes($text))
    Write-Output "$old -> $($map[$old])"
}
