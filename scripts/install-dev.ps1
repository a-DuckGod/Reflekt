# Installs (or removes) a development build of Reflekt for Premiere Pro / Media Encoder.
#
#   scripts\install-dev.ps1              install from .\build\bin
#   scripts\install-dev.ps1 -Uninstall   remove everything this script installed
#
# Layout (same pattern as other FFmpeg-based Adobe exporters):
#   <MediaCore>\Reflekt\Reflekt.prm          thin plug-in, scanned by Premiere, AME, PProHeadless
#   C:\Program Files\Reflekt\bin\            reflekt_core.dll + private FFmpeg (bin\ffmpeg\*.dll),
#                                            ReflektStudio.exe + its Qt runtime (Qt6*.dll, qml\, platforms\, ...)
#   C:\Program Files\Reflekt\library\        built-in scenes, copied into the user's store on first use
#   HKLM\SOFTWARE\Reflekt  InstallDir         where the plug-in finds the core
# <MediaCore> comes from HKLM\SOFTWARE\Adobe\Premiere Pro\<ver>\CommonPluginInstallPath.
param([switch]$Uninstall, [string]$Build = "$PSScriptRoot\..\build")
$ErrorActionPreference = 'Stop'

$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) {
    # Re-launch elevated (one UAC prompt) and wait; output goes to a log next to this script.
    $log = Join-Path $env:TEMP "reflekt-install.log"
    Remove-Item $log -ErrorAction SilentlyContinue
    $cmd = "& '$PSCommandPath' -Build '$((Resolve-Path $Build).Path)'$(if ($Uninstall) { ' -Uninstall' }) *> '$log'; exit `$LASTEXITCODE"
    $p = Start-Process pwsh -Verb RunAs -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-Command', $cmd) -Wait -PassThru -WindowStyle Hidden
    if (Test-Path $log) { Get-Content $log }
    exit $p.ExitCode
}

$running = Get-Process | Where-Object { $_.ProcessName -match '^(Adobe Premiere Pro|Adobe Media Encoder|PProHeadless)$' }
if ($running) { throw "Close Premiere Pro / Media Encoder first ($($running.ProcessName -join ', '))." }

function Get-MediaCore {
    $keys = Get-ChildItem 'HKLM:\SOFTWARE\Adobe\Premiere Pro' -ErrorAction SilentlyContinue |
        Where-Object { $_.PSChildName -match '^\d+(\.\d+)+$' } | Sort-Object { [version]$_.PSChildName } -Descending
    foreach ($k in $keys) {
        $v = (Get-ItemProperty $k.PSPath -ErrorAction SilentlyContinue).CommonPluginInstallPath
        if ($v) { return $v.TrimEnd('\') }
    }
    $v = (Get-ItemProperty 'HKLM:\SOFTWARE\Adobe\Premiere Pro\CurrentVersion' -ErrorAction SilentlyContinue).'Plug-InsDir'
    if ($v) { return $v.TrimEnd('\') }
    return 'C:\Program Files\Adobe\Common\Plug-ins\7.0\MediaCore'
}

$mediaCore = Get-MediaCore
$prmDir = Join-Path $mediaCore 'Reflekt'
$installDir = Join-Path $env:ProgramFiles 'Reflekt'

if ($Uninstall) {
    Remove-Item -Recurse -Force $prmDir, $installDir -ErrorAction SilentlyContinue
    Remove-Item 'HKLM:\SOFTWARE\Reflekt' -Recurse -ErrorAction SilentlyContinue
    Write-Output "Removed $prmDir, $installDir and HKLM\SOFTWARE\Reflekt (your scenes in %LOCALAPPDATA%\Reflekt are kept)."
    exit 0
}

$bin = (Resolve-Path "$Build\bin").Path
foreach ($f in 'Reflekt.prm', 'reflekt_core.dll', 'ffmpeg\rkcodec-62.dll') {
    if (-not (Test-Path "$bin\$f")) { throw "Missing $bin\$f — run build.cmd first." }
}

$studio = Test-Path "$bin\ReflektStudio.exe"
if ($studio -and (Get-Process ReflektStudio, ReflektTranscode -ErrorAction SilentlyContinue)) { throw "Close Reflekt Studio and Reflekt Transcode first." }

# Old FFmpeg DLLs (e.g. standard names from an earlier build) and old Qt files must not linger next to the new ones.
Remove-Item "$installDir\bin\ffmpeg", "$installDir\bin\qml", "$installDir\bin\platforms", "$installDir\bin\imageformats" -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$installDir\bin\Qt6*.dll" -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $prmDir, "$installDir\bin\ffmpeg", "$installDir\library" | Out-Null
Copy-Item "$bin\Reflekt.prm" $prmDir -Force
Copy-Item "$bin\reflekt_core.dll" "$installDir\bin" -Force
Copy-Item "$bin\reflekt-cli.exe" "$installDir\bin" -Force -ErrorAction SilentlyContinue
Copy-Item "$bin\reflekt-encoder.exe" "$installDir\bin" -Force -ErrorAction SilentlyContinue  # the optional out-of-process encoder
Copy-Item "$bin\ffmpeg\*.dll" "$installDir\bin\ffmpeg" -Force
Copy-Item "$PSScriptRoot\..\library\*.json" "$installDir\library" -Force
if ($studio) {
    # Studio and the Qt runtime that windeployqt put next to it at build time. The plug-in's
    # "Open in Reflekt Studio" button starts bin\ReflektStudio.exe --scene <id>. Premiere never
    # loads these DLLs: the core is loaded by full path with LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR.
    Copy-Item "$bin\ReflektStudio.exe", "$bin\Qt6*.dll", "$bin\dxcompiler.dll", "$bin\dxil.dll" "$installDir\bin" -Force
    Copy-Item "$bin\ReflektTranscode.exe" "$installDir\bin" -Force -ErrorAction SilentlyContinue
    foreach ($d in 'qml', 'platforms', 'imageformats') { Copy-Item "$bin\$d" "$installDir\bin" -Recurse -Force }
}
# Optional: the plug-in falls back to %ProgramFiles%\Reflekt\bin when this key is missing.
# Some security products block HKLM\SOFTWARE writes even from elevated processes.
try {
    New-Item 'HKLM:\SOFTWARE\Reflekt' -Force -ErrorAction Stop | Out-Null
    Set-ItemProperty 'HKLM:\SOFTWARE\Reflekt' -Name InstallDir -Value $installDir -ErrorAction Stop
    Set-ItemProperty 'HKLM:\SOFTWARE\Reflekt' -Name Version -Value '0.1.0-dev' -ErrorAction Stop
} catch {
    Write-Output "Note: could not write HKLM\SOFTWARE\Reflekt ($($_.Exception.Message)); using the default location."
}

# Verify what we installed.
$ok = (Test-Path "$prmDir\Reflekt.prm") -and (Test-Path "$installDir\bin\reflekt_core.dll") -and ((Get-ChildItem "$installDir\bin\ffmpeg\*.dll").Count -ge 6)
if ($studio) { $ok = $ok -and (Test-Path "$installDir\bin\ReflektStudio.exe") -and (Test-Path "$installDir\bin\platforms\qwindows.dll") }
Write-Output "Plug-in : $prmDir\Reflekt.prm"
Write-Output "Core    : $installDir\bin"
Write-Output "Library : $installDir\library ($((Get-ChildItem "$installDir\library").Count) scenes)"
Write-Output "Studio  : $(if ($studio) { "$installDir\bin\ReflektStudio.exe" } else { 'not built (Qt 6.8 missing)' })"
Write-Output ($(if ($ok) { 'INSTALL OK' } else { 'INSTALL INCOMPLETE' }))
exit ($(if ($ok) { 0 } else { 1 }))
