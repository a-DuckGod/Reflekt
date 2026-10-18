# Builds build\installer\Reflekt-<version>-setup.exe from the current build.
#   scripts\build-installer.ps1 [-Build .\build]
param([string]$Build = "$PSScriptRoot\..\build")
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..").Path
& "$PSScriptRoot\stage-release.ps1" -Build $Build
$version = ([regex]::Match((Get-Content "$root\cmake\Product.cmake" -Raw), 'REFLEKT_VERSION\s+"([^"]+)"')).Groups[1].Value
$iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe") |
    Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw "Inno Setup 6 not found (winget install JRSoftware.InnoSetup)." }
$stage = (Resolve-Path "$Build\stage").Path
$out = Join-Path (Resolve-Path $Build).Path 'installer'
& $iscc /Qp "/DAppVersion=$version" "/DStage=$stage" "/DOutDir=$out" "$root\installer\reflekt.iss"
if ($LASTEXITCODE) { throw "ISCC failed ($LASTEXITCODE)" }
$exe = Join-Path $out "Reflekt-$version-setup.exe"
$hash = (Get-FileHash $exe -Algorithm SHA256).Hash.ToLower()
Write-Output ("{0}  {1:N1} MB  sha256 {2}" -f $exe, ((Get-Item $exe).Length / 1MB), $hash)
