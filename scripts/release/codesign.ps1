# Authenticode-signs Windows files (exe, dll, prm) so Windows SmartScreen and antivirus tools
# can see who published them. Used by the GitHub release workflow and by Inno Setup's SignTool
# (build-installer.ps1 -SignCommand), and works the same on a PC.
#
#   scripts\release\codesign.ps1 <file> [<file> ...]
#
# The signing service is picked by the environment variable REFLEKT_CODESIGN:
#   certum   Certum "Open Source Code Signing in the cloud" (SimplySign), signed with the
#            ssign tool (https://crates.io/crates/ssign) from CERTUM_EMAIL and CERTUM_OTP
#            (the SimplySign TOTP seed). See docs/release-on-github.md.
#   none     (or unset) nothing is signed; the files stay as they are.
# Each file is checked afterwards: its signature must be valid, or the script fails.
param([Parameter(Mandatory, ValueFromRemainingArguments)] [string[]]$Files)
$ErrorActionPreference = 'Stop'

$provider = "$env:REFLEKT_CODESIGN".Trim().ToLower()
if (-not $provider -or $provider -eq 'none') {
    Write-Output "Code signing is off (REFLEKT_CODESIGN is not set); $($Files.Count) file(s) left unsigned."
    exit 0
}
if ($provider -ne 'certum') { throw "Unknown REFLEKT_CODESIGN '$provider' (expected certum or none)." }
if (-not $env:CERTUM_EMAIL -or -not $env:CERTUM_OTP) { throw "REFLEKT_CODESIGN=certum needs CERTUM_EMAIL and CERTUM_OTP." }
$ssign = Get-Command ssign -ErrorAction SilentlyContinue
if (-not $ssign) { throw "ssign isn't installed (cargo install ssign --locked)." }

# ssign knows files by their extension (.exe, .dll, ...). Reflekt.prm is a DLL, and Inno Setup
# hands its uninstaller over under a temporary name, so those are signed as a copy named .dll/.exe.
$work = Join-Path ([IO.Path]::GetTempPath()) ("reflekt-codesign-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $work | Out-Null
try {
    $jobs = @()
    $i = 0
    foreach ($f in $Files) {
        $item = Get-Item -LiteralPath $f
        $ext = $item.Extension.ToLower()
        if ($ext -in '.exe', '.dll') {
            $jobs += [pscustomobject]@{ Original = $item.FullName; Signed = $item.FullName }
        } else {
            # A PE file's header says whether it's a DLL (IMAGE_FILE_DLL in the COFF characteristics).
            $bytes = [IO.File]::ReadAllBytes($item.FullName)
            $pe = [BitConverter]::ToInt32($bytes, 0x3C)
            $isDll = ([BitConverter]::ToUInt16($bytes, $pe + 22) -band 0x2000) -ne 0
            $copy = Join-Path $work ("{0}-{1}{2}" -f $i, $item.BaseName, $(if ($isDll) { '.dll' } else { '.exe' }))
            Copy-Item -LiteralPath $item.FullName $copy
            $jobs += [pscustomobject]@{ Original = $item.FullName; Signed = $copy }
        }
        $i++
    }

    # One login for the whole batch. The seed is read from the environment, never the command line.
    & $ssign.Source @($jobs.Signed)
    if ($LASTEXITCODE) { throw "ssign failed ($LASTEXITCODE)." }

    foreach ($j in $jobs) {
        $sig = Get-AuthenticodeSignature -LiteralPath $j.Signed
        if ($sig.Status -ne 'Valid') { throw "$($j.Original): signature is $($sig.Status) ($($sig.StatusMessage))." }
        if (-not $sig.TimeStamperCertificate) { throw "$($j.Original): signed without a timestamp, so the signature would expire with the certificate." }
        if ($j.Signed -ne $j.Original) { Copy-Item -LiteralPath $j.Signed $j.Original -Force }
        Write-Output ("Signed {0}  ({1})" -f (Split-Path $j.Original -Leaf), $sig.SignerCertificate.GetNameInfo('SimpleName', $false))
    }
} finally {
    Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
}
