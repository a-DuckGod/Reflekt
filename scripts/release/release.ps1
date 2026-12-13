# Publishes a Reflekt release on GitHub. Installed copies find it within a day and update
# themselves (Settings > Updates); nobody has to download anything by hand.
#
#   scripts\release\release.ps1 -Notes "What changed"  [-DryRun] [-SkipTests] [-AnyBranch]
#
# Before: raise REFLEKT_VERSION in cmake\Product.cmake, commit, and push (merged into main).
# The script then
#   1. checks that the version is newer than the latest release, nothing is uncommitted or
#      untracked (outside docs\ and top-level notes), HEAD is on GitHub (on main, unless
#      -AnyBranch) and the signing key matches scripts\release\update-public-key.txt;
#   2. builds (build.cmd), runs the test suites (unless -SkipTests) and builds the installer;
#   3. signs latest.json for the installer's download address (publish-update.ps1);
#   4. creates the GitHub release v<version> as a draft with the installer, latest.json and
#      latest.json.sig, and publishes it once all three are up. Installed copies read
#      https://github.com/<repo>/releases/latest/download/latest.json.
# -DryRun does steps 2 and 3 and uploads nothing; the checks of step 1 only warn.
param(
    [Parameter(Mandatory)] [string]$Notes,
    [switch]$DryRun,
    [switch]$SkipTests,
    [switch]$AnyBranch,
    [string]$KeyFile = (Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'Reflekt release key\reflekt-update-key.pem')
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
function Step([string]$m) { Write-Host "== $m" -ForegroundColor Cyan }
function Check([bool]$ok, [string]$m) {  # a dry run only warns
    if ($ok) { return }
    if ($DryRun) { Write-Warning $m } else { throw $m }
}

$product = Get-Content "$root\cmake\Product.cmake" -Raw
$version = [regex]::Match($product, 'REFLEKT_VERSION\s+"([0-9]+\.[0-9]+\.[0-9]+)"').Groups[1].Value
$repo = [regex]::Match($product, 'REFLEKT_RELEASES_REPO\s+"([^"]+)"').Groups[1].Value
if (-not $version -or -not $repo) { throw "Can't read REFLEKT_VERSION (x.y.z) and REFLEKT_RELEASES_REPO from cmake\Product.cmake." }
$tag = "v$version"
$feed = "https://github.com/$repo/releases/latest/download/latest.json"
Step "Reflekt $version for github.com/$repo$(if ($DryRun) { ' (dry run)' })"

# ---- 1. checks ----
gh auth status *> $null
if ($LASTEXITCODE) { throw "The GitHub CLI isn't signed in: run gh auth login." }
gh release view $tag --repo $repo *> $null
Check ([bool]$LASTEXITCODE) "$tag is already released. Raise REFLEKT_VERSION in cmake\Product.cmake first."
$latest = gh release view --repo $repo --json tagName -q .tagName 2> $null
if ($LASTEXITCODE) { $latest = $null }
Check (-not ($latest -and [version]($latest.TrimStart('v')) -ge [version]$version)) "The latest release is $latest; $version must be newer."

Push-Location $root
try {
    Check (-not (git status --porcelain --untracked-files=no)) "There are uncommitted changes. Commit them first: a release must match a commit on GitHub."
    # Untracked files can feed the build as well (a source file, a scene in library\, the update
    # key) and a checkout of the release's commit wouldn't have them. Top-level notes and docs\ can't.
    $untracked = @(git ls-files --others --exclude-standard | Where-Object { $_ -notmatch '^[^/]+\.md$' -and $_ -notmatch '^docs/' })
    Check ($untracked.Count -eq 0) ("Untracked files would go into the build but not into the release's commit. Commit, delete or ignore them:`n   " +
        (($untracked | Select-Object -First 10) -join "`n   ") + $(if ($untracked.Count -gt 10) { "`n   and $($untracked.Count - 10) more" }))
    git fetch --quiet origin
    $head = (git rev-parse HEAD).Trim()
    Check ([bool](git branch -r --contains $head)) "HEAD ($head) isn't on GitHub yet: push it first."
    if (-not $AnyBranch) {
        git merge-base --is-ancestor $head origin/main
        Check (-not $LASTEXITCODE) "HEAD isn't on origin/main. Merge it first, or pass -AnyBranch."
    }

    $pubFile = Join-Path $PSScriptRoot 'update-public-key.txt'
    if (-not (Test-Path $pubFile)) { throw "scripts\release\update-public-key.txt is missing: run scripts\release\new-signing-key.ps1 once and commit that file." }
    if (-not (Test-Path $KeyFile)) { throw "The private signing key isn't at $KeyFile (pass -KeyFile)." }
    $ec = [System.Security.Cryptography.ECDsa]::Create()
    $ec.ImportFromPem((Get-Content $KeyFile -Raw))
    $q = $ec.ExportParameters($false).Q
    $pub = [Convert]::ToBase64String([byte[]]($q.X + $q.Y))
    if ($pub -ne (Get-Content $pubFile -Raw).Trim()) { throw "$KeyFile doesn't match update-public-key.txt: installed copies would reject this release." }

    # ---- 2. build, test, installer ----
    Step "Build"
    & "$root\build.cmd"
    if ($LASTEXITCODE) { throw "The build failed." }
    $cfg = Get-Content "$root\build\generated\reflekt\product_config.h" -Raw
    if (-not $cfg.Contains("`"$feed`"") -or -not $cfg.Contains("`"$pub`"")) {
        throw "This build doesn't check $feed with this key. Is REFLEKT_UPDATE_URL or REFLEKT_UPDATE_PUBKEY set in build\CMakeCache.txt?"
    }

    if (-not $SkipTests) {
        Step "Tests"
        $logs = Join-Path $root 'build\release-logs'
        New-Item -ItemType Directory -Force $logs | Out-Null
        $store = Join-Path ([IO.Path]::GetTempPath()) ("reflekt-release-tests-" + [guid]::NewGuid().ToString('N'))
        $env:REFLEKT_STORE_DIR = $store
        $oldPath = $env:PATH
        $env:PATH = "$root\third_party\qt\6.8.3\msvc2022_64\bin;$env:PATH"
        Push-Location "$root\build\bin"
        try {
            foreach ($t in 'reflekt-tests', 'studio-tests', 'transcode-tests') {
                $log = Join-Path $logs "$t.txt"
                & "$root\build\bin\$t.exe" *> $log
                if ($LASTEXITCODE) { Get-Content $log -Tail 30; throw "$t failed (log: $log)." }
                Write-Host "   $t passed"
            }
        } finally {
            Pop-Location
            $env:PATH = $oldPath
            Remove-Item env:REFLEKT_STORE_DIR
            Remove-Item $store -Recurse -Force -ErrorAction SilentlyContinue
        }
    }

    Step "Installer"
    & "$root\scripts\build-installer.ps1"
    $setup = Join-Path $root "build\installer\Reflekt-$version-setup.exe"
    if (-not (Test-Path $setup)) { throw "No $setup after build-installer.ps1." }

    # ---- 3. sign ----
    Step "Sign"
    $out = Join-Path $root 'build\publish'
    Remove-Item $out -Recurse -Force -ErrorAction SilentlyContinue
    & "$PSScriptRoot\publish-update.ps1" -Setup $setup -DownloadUrl "https://github.com/$repo/releases/download/$tag/Reflekt-$version-setup.exe" `
        -Notes $Notes -KeyFile $KeyFile -Out $out
    $files = @("Reflekt-$version-setup.exe", 'latest.json', 'latest.json.sig') | ForEach-Object { Join-Path $out $_ }
    if ($DryRun) {
        Step "Dry run: nothing uploaded. The release would be $tag at $head with:"
        $files | ForEach-Object { Write-Host "   $_" }
        return
    }

    # ---- 4. publish ----
    Step "GitHub release $tag"
    # The release page links the code signing policy; the notes in latest.json stay as written.
    $body = "$Notes`n`n[Code signing policy](https://github.com/$repo/blob/main/docs/code-signing-policy.md)"
    gh release create $tag --repo $repo --target $head --title "Reflekt $version" --notes $body --draft @files
    if ($LASTEXITCODE) { throw "gh release create failed. If a draft was left: gh release delete $tag --repo $repo --yes" }
    gh release edit $tag --repo $repo --draft=false --latest
    if ($LASTEXITCODE) { throw "Publishing the draft failed. Finish it on GitHub (Releases) or: gh release edit $tag --repo $repo --draft=false --latest" }

    # What installed copies will read from now on.
    $expected = (Get-FileHash (Join-Path $out 'latest.json')).Hash
    $tmp = New-TemporaryFile
    $ok = $false
    foreach ($try in 1..6) {
        try {
            Invoke-WebRequest $feed -OutFile $tmp -UseBasicParsing
            if ((Get-FileHash $tmp).Hash -eq $expected) { $ok = $true; break }
        } catch { }
        Start-Sleep -Seconds 5
    }
    Remove-Item $tmp -ErrorAction SilentlyContinue
    if ($ok) { Step "Published. Installed copies pick up Reflekt $version within a day (or Settings > Updates > Check now)." }
    else { Write-Warning "Published, but $feed doesn't serve the new latest.json yet. Check the release page on GitHub." }
} finally {
    Pop-Location
}
