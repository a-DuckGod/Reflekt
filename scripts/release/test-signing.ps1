# Checks that what the release scripts sign is accepted by Reflekt's verifier:
# throwaway key -> publish-update.ps1 on a dummy installer -> studio-tests interop case.
param([string]$Build = "$PSScriptRoot\..\..\build", [string]$QtBin = "$PSScriptRoot\..\..\third_party\qt\6.8.3\msvc2022_64\bin")
$ErrorActionPreference = 'Stop'
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("reflekt-signing-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $tmp | Out-Null
try {
    $key = Join-Path $tmp 'key.pem'
    $pub = (& "$PSScriptRoot\new-signing-key.ps1" -KeyFile $key -PublicKeyFile (Join-Path $tmp 'key.pub') |
        Select-String 'REFLEKT_UPDATE_PUBKEY').ToString().Split(': ')[-1].Trim()
    $setup = Join-Path $tmp 'Reflekt-9.9.9-setup.exe'
    [IO.File]::WriteAllBytes($setup, [byte[]](1..200))
    & "$PSScriptRoot\publish-update.ps1" -Setup $setup -DownloadUrl 'https://updates.example.com/reflekt/Reflekt-9.9.9-setup.exe' `
        -Notes 'Interop test: ünïcödé notes' -KeyFile $key -Out (Join-Path $tmp 'out') | Out-Null
    $env:RK_INTEROP_DIR = Join-Path $tmp 'out'
    $env:RK_INTEROP_PUBKEY = $pub
    $qt = Resolve-Path $QtBin
    $env:PATH = "$qt;$env:PATH"
    $log = Join-Path $tmp 'result.txt'
    & (Join-Path (Resolve-Path $Build) 'bin\studio-tests.exe') updateSignedByReleaseScript -o "$log,txt"
    $code = $LASTEXITCODE
    Get-Content $log | Select-String 'PASS|FAIL|SKIP|Totals'
    if (Select-String -Path $log -Pattern 'SKIP ' -Quiet) { throw 'The interop check was skipped.' }
    exit $code
} finally {
    Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
