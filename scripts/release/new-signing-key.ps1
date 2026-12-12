# Creates the update-signing key pair (ECDSA P-256). Run once, before the first release.
#
#   scripts\release\new-signing-key.ps1 [-KeyFile <path>] [-PublicKeyFile <path>]
#
# The PRIVATE key stays on this PC (default: Documents\Reflekt release key\). Back it up
# somewhere offline: without it you can't publish updates that existing installs accept,
# and anyone who has it can. Never put it in the repository or on GitHub.
# The PUBLIC key is written to scripts\release\update-public-key.txt, which the build reads
# (cmake\Product.cmake). Commit that file: builds from then on check for updates.
param(
    [string]$KeyFile = (Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'Reflekt release key\reflekt-update-key.pem'),
    [string]$PublicKeyFile = (Join-Path $PSScriptRoot 'update-public-key.txt')
)
$ErrorActionPreference = 'Stop'
if (Test-Path $KeyFile) { throw "$KeyFile already exists. Delete it yourself if you really want a new key (existing installs will reject updates signed with it)." }
if (Test-Path $PublicKeyFile) {
    throw "$PublicKeyFile already exists: Reflekt already has a release key, and installed copies only accept updates signed with it. Delete that file yourself only if its private key is lost."
}
New-Item -ItemType Directory -Force (Split-Path $KeyFile) | Out-Null
$ec = [System.Security.Cryptography.ECDsa]::Create([System.Security.Cryptography.ECCurve+NamedCurves]::nistP256)
Set-Content -Path $KeyFile -Value $ec.ExportPkcs8PrivateKeyPem() -NoNewline
# Only the current user may read it.
icacls $KeyFile /inheritance:r /grant:r "$($env:USERNAME):(R,W)" | Out-Null
$q = $ec.ExportParameters($false).Q
$pub = [Convert]::ToBase64String([byte[]]($q.X + $q.Y))
Set-Content -Path $PublicKeyFile -Value $pub -NoNewline -Encoding ascii
Write-Output "Private key: $KeyFile  (back it up offline)"
Write-Output "Public key (REFLEKT_UPDATE_PUBKEY): $pub"
Write-Output "Written to $PublicKeyFile; commit it, and builds from then on check for updates."
