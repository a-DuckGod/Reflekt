# Turns a staged build (scripts\stage-release.ps1) into what a release uploads: code-signs
# Reflekt's own binaries, builds and code-signs setup.exe, then writes and signs latest.json.
# The GitHub release workflow (.github/workflows/release.yml) runs it; it works on a PC too.
#
#   scripts\release\ci-package.ps1 -Build <dir holding stage\> -DownloadUrl <https://...setup.exe>
#       -KeyFile <update signing key> [-Notes "What changed"] [-Out <dir>]
#
# Code signing follows REFLEKT_CODESIGN (see codesign.ps1); unset means unsigned, as before.
# Checks at the end: latest.json's signature verifies with the key's public half, its SHA-256
# matches setup.exe, and (when signing) every signed file has a valid signature.
param(
    [Parameter(Mandatory)] [string]$Build,
    [Parameter(Mandatory)] [string]$DownloadUrl,
    [Parameter(Mandatory)] [string]$KeyFile,
    [string]$Notes = "",
    [string]$Out = (Join-Path $Build 'publish')
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$stage = (Resolve-Path (Join-Path $Build 'stage')).Path
$version = [regex]::Match((Get-Content "$root\cmake\Product.cmake" -Raw), 'REFLEKT_VERSION\s+"([0-9]+\.[0-9]+\.[0-9]+)"').Groups[1].Value
if (-not $version) { throw "Can't read REFLEKT_VERSION from cmake\Product.cmake." }
$signing = "$env:REFLEKT_CODESIGN".Trim() -and "$env:REFLEKT_CODESIGN".Trim().ToLower() -ne 'none'

# ---- 1. Reflekt's own binaries (FFmpeg and Qt are third-party and keep their own state) ----
$own = @('bin\reflekt_core.dll', 'bin\ReflektStudio.exe', 'bin\ReflektTranscode.exe', 'bin\reflekt-cli.exe',
         'bin\reflekt-encoder.exe', 'plugin\Reflekt.prm') | ForEach-Object { Join-Path $stage $_ }
if ($signing) {
    Write-Host "== Code-signing Reflekt's binaries ($env:REFLEKT_CODESIGN)" -ForegroundColor Cyan
    & "$PSScriptRoot\codesign.ps1" @own
    if ($LASTEXITCODE) { throw "Code signing failed." }
} else {
    Write-Warning "REFLEKT_CODESIGN isn't set: setup.exe and Reflekt's binaries are not code-signed, so Windows SmartScreen will warn on download."
}

# ---- 2. setup.exe (Inno Setup signs it and its uninstaller through the same script) ----
Write-Host "== Installer" -ForegroundColor Cyan
$signArgs = @{}
if ($signing) {
    $signArgs.SignCommand = 'pwsh -NoLogo -NoProfile -NonInteractive -File $q' + (Join-Path $PSScriptRoot 'codesign.ps1') + '$q $f'
}
& "$root\scripts\build-installer.ps1" -Build $Build -NoStage @signArgs
$setup = Join-Path $Build "installer\Reflekt-$version-setup.exe"
if (-not (Test-Path $setup)) { throw "No $setup after build-installer.ps1." }
if ($signing) {
    $sig = Get-AuthenticodeSignature -LiteralPath $setup
    if ($sig.Status -ne 'Valid') { throw "setup.exe's signature is $($sig.Status) ($($sig.StatusMessage))." }
    Write-Host "   setup.exe signed by $($sig.SignerCertificate.GetNameInfo('SimpleName', $false))"
}

# ---- 3. latest.json + signature (after code signing: the manifest carries setup.exe's final SHA-256) ----
Write-Host "== Update manifest" -ForegroundColor Cyan
Remove-Item $Out -Recurse -Force -ErrorAction SilentlyContinue
& "$PSScriptRoot\publish-update.ps1" -Setup $setup -DownloadUrl $DownloadUrl -Notes $Notes -KeyFile $KeyFile -Out $Out
if (-not $?) { throw "publish-update.ps1 failed." }

$manifest = [IO.File]::ReadAllBytes((Join-Path $Out 'latest.json'))
$signature = [Convert]::FromBase64String((Get-Content (Join-Path $Out 'latest.json.sig') -Raw).Trim())
$ec = [System.Security.Cryptography.ECDsa]::Create()
$ec.ImportFromPem((Get-Content $KeyFile -Raw))
$check = [System.Security.Cryptography.ECDsa]::Create($ec.ExportParameters($false))
if (-not $check.VerifyData($manifest, $signature, [System.Security.Cryptography.HashAlgorithmName]::SHA256)) {
    throw "latest.json.sig doesn't verify with the key's public half."
}
$m = [Text.Encoding]::UTF8.GetString($manifest) | ConvertFrom-Json
$published = Join-Path $Out "Reflekt-$version-setup.exe"
if ($m.sha256 -ne (Get-FileHash $published -Algorithm SHA256).Hash.ToLower()) { throw "latest.json's SHA-256 doesn't match the setup.exe beside it." }
if ($m.version -ne $version -or $m.url -ne $DownloadUrl) { throw "latest.json names $($m.version) at $($m.url), expected $version at $DownloadUrl." }
Write-Host "   latest.json: Reflekt $version, $([math]::Round($m.size / 1MB, 1)) MB, signature verified"
