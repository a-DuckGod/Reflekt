# Signs a release and lays out the files to upload to the update host.
#
#   scripts\release\publish-update.ps1 -Setup build\installer\Reflekt-0.2.0-setup.exe
#       -DownloadUrl https://updates.example.com/reflekt/Reflekt-0.2.0-setup.exe
#       [-Notes "What changed"] [-KeyFile <private key>] [-Out build\publish]
#
# Writes to -Out:
#   latest.json       version, date, notes, download URL, SHA-256 and size of setup.exe
#   latest.json.sig   ECDSA P-256 signature of latest.json's exact bytes (base64)
#   <setup.exe>       copy, for hosts that serve the installer too
# Upload latest.json and latest.json.sig to the folder REFLEKT_UPDATE_URL points at, and the
# installer to -DownloadUrl (same host or e.g. GitHub Releases). Upload the installer FIRST,
# then the manifest, so no client ever sees a manifest whose download isn't there yet.
param(
    [Parameter(Mandatory)] [string]$Setup,
    [Parameter(Mandatory)] [string]$DownloadUrl,
    [string]$Notes = "",
    [string]$KeyFile = (Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'Reflekt release key\reflekt-update-key.pem'),
    [string]$Out = "$PSScriptRoot\..\..\build\publish"
)
$ErrorActionPreference = 'Stop'
if (-not $DownloadUrl.StartsWith('https://')) { throw "The download URL must be HTTPS." }
$setupItem = Get-Item $Setup
$version = [regex]::Match($setupItem.Name, 'Reflekt-([0-9.]+)-setup\.exe').Groups[1].Value
if (-not $version) { throw "Can't read the version from $($setupItem.Name) (expected Reflekt-<version>-setup.exe)." }

$manifest = [ordered]@{
    product  = 'Reflekt'
    version  = $version
    released = (Get-Date).ToString('yyyy-MM-dd')
    notes    = $Notes
    url      = $DownloadUrl
    sha256   = (Get-FileHash $setupItem.FullName -Algorithm SHA256).Hash.ToLower()
    size     = $setupItem.Length
}
$bytes = [System.Text.Encoding]::UTF8.GetBytes(($manifest | ConvertTo-Json -Compress))

$ec = [System.Security.Cryptography.ECDsa]::Create()
$ec.ImportFromPem((Get-Content $KeyFile -Raw))
# IEEE P1363 (r||s), what Windows' BCryptVerifySignature expects.
$sig = $ec.SignData($bytes, [System.Security.Cryptography.HashAlgorithmName]::SHA256)

New-Item -ItemType Directory -Force $Out | Out-Null
[System.IO.File]::WriteAllBytes((Join-Path $Out 'latest.json'), $bytes)
[System.IO.File]::WriteAllText((Join-Path $Out 'latest.json.sig'), [Convert]::ToBase64String($sig))
Copy-Item $setupItem.FullName $Out -Force
$q = $ec.ExportParameters($false).Q
Write-Output "Signed Reflekt $version with public key $([Convert]::ToBase64String([byte[]]($q.X + $q.Y)))"
Write-Output "Upload from $((Resolve-Path $Out).Path): $($setupItem.Name) first, then latest.json and latest.json.sig"
