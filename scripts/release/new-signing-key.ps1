# Creates the update-signing key pair (ECDSA P-256). Run once.
#
#   scripts\release\new-signing-key.ps1 [-KeyFile <path>]
#
# The PRIVATE key stays on this PC (default: Documents\Reflekt release key\). Back it up
# somewhere offline: without it you can't publish updates that existing installs accept,
# and anyone who has it can. Never put it on the update server or in the repository.
# The PUBLIC key printed at the end goes into the build:
#   build.cmd -DREFLEKT_UPDATE_URL=https://<your host>/reflekt/latest.json -DREFLEKT_UPDATE_PUBKEY=<public key>
param([string]$KeyFile = (Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'Reflekt release key\reflekt-update-key.pem'))
$ErrorActionPreference = 'Stop'
if (Test-Path $KeyFile) { throw "$KeyFile already exists. Delete it yourself if you really want a new key (existing installs will reject updates signed with it)." }
New-Item -ItemType Directory -Force (Split-Path $KeyFile) | Out-Null
$ec = [System.Security.Cryptography.ECDsa]::Create([System.Security.Cryptography.ECCurve+NamedCurves]::nistP256)
Set-Content -Path $KeyFile -Value $ec.ExportPkcs8PrivateKeyPem() -NoNewline
# Only the current user may read it.
icacls $KeyFile /inheritance:r /grant:r "$($env:USERNAME):(R,W)" | Out-Null
$q = $ec.ExportParameters($false).Q
$pub = [Convert]::ToBase64String([byte[]]($q.X + $q.Y))
Write-Output "Private key: $KeyFile  (back it up offline)"
Write-Output "Public key (REFLEKT_UPDATE_PUBKEY): $pub"
