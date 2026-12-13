# Builds build\installer\Reflekt-<version>-setup.exe from the current build.
#   scripts\build-installer.ps1 [-Build .\build] [-NoStage] [-SignCommand <command>]
# -NoStage takes build\stage as it is (e.g. after its files were code-signed) instead of staging
# again from build\bin.
# -SignCommand has Inno Setup Authenticode-sign setup.exe and its uninstaller with that command:
# $f stands for the quoted file and $q for a quote, e.g.
#   -SignCommand 'pwsh -NoProfile -File $qC:\src\Reflekt\scripts\release\codesign.ps1$q $f'
param([string]$Build = "$PSScriptRoot\..\build", [switch]$NoStage, [string]$SignCommand)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..").Path
if (-not $NoStage) { & "$PSScriptRoot\stage-release.ps1" -Build $Build }
$version = ([regex]::Match((Get-Content "$root\cmake\Product.cmake" -Raw), 'REFLEKT_VERSION\s+"([^"]+)"')).Groups[1].Value
$iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe") |
    Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw "Inno Setup 6 not found (winget install JRSoftware.InnoSetup)." }
$stage = (Resolve-Path "$Build\stage").Path
$out = Join-Path (Resolve-Path $Build).Path 'installer'
$sign = @()
if ($SignCommand) { $sign = @('/DSignTool=reflekt', "/Sreflekt=$SignCommand") }
& $iscc /Qp "/DAppVersion=$version" "/DStage=$stage" "/DOutDir=$out" @sign "$root\installer\reflekt.iss"
if ($LASTEXITCODE) { throw "ISCC failed ($LASTEXITCODE)" }
$exe = Join-Path $out "Reflekt-$version-setup.exe"
$hash = (Get-FileHash $exe -Algorithm SHA256).Hash.ToLower()
Write-Output ("{0}  {1:N1} MB  sha256 {2}" -f $exe, ((Get-Item $exe).Length / 1MB), $hash)
