# Updates: how people get new versions

Nobody downloads updates by hand. After the first install, Reflekt Studio and Reflekt Transcode check a small
**signed manifest** shortly after they start and then every hour while open (soon after the PC wakes from sleep,
too). What they do with a new version is set in
Settings → Updates:

- **Install updates automatically** (the default): the new installer downloads in the background and runs when you
  close Reflekt. Windows asks once for administrator rights (Reflekt lives in Program Files and in Adobe's
  plug-in folder), the update installs silently with the previous choices and Adobe host folders, and the next
  start is the new version. It waits for a later close while Premiere Pro, Media Encoder, or the other Reflekt
  app is running, and never runs during shutdown.
- **Off**: a small **Update** button appears at the top of the window when a new version is out. Clicking it
  downloads the update; the app then closes, updates, and reopens. Transcode doesn't update while files are
  encoding.
- **Check for updates automatically** off: Reflekt only looks when you click Check now.

A copy run from a build folder (not installed by `setup.exe`) only offers updates. It never installs them by
itself. Pushing commits to GitHub doesn't reach anyone. People get a new version when you publish a **release**.

## Where the files are

The feed is this repository's latest GitHub release:

```
https://github.com/a-DuckGod/Reflekt/releases/latest/download/latest.json      what the apps read
https://github.com/a-DuckGod/Reflekt/releases/latest/download/latest.json.sig  its signature
https://github.com/a-DuckGod/Reflekt/releases/download/v<version>/Reflekt-<version>-setup.exe
```

`latest.json` holds `{"product","version","released","notes","url","sha256","size"}`. The notes appear in Settings
→ Updates.

## Why it's signed

Anyone who took over the GitHub account or the download path could otherwise push their own installer to every
Reflekt install. So:
- Reflekt accepts a manifest only if it carries a valid ECDSA P-256 signature from **your** key. The public half is
  built into Reflekt (`scripts/release/update-public-key.txt`).
- The private key stays on your PC, unless you choose to release from GitHub
  ([release-on-github.md](release-on-github.md)): then a copy lives only in an encrypted secret of a protected
  GitHub environment, which only the release job can read.
- The installer is accepted only if its SHA-256 matches the signed manifest. It's checked after the download,
  and again right before it runs.
- Only HTTPS addresses are accepted. Plain HTTP works only for `localhost`, for tests.

## One-time setup

1. **Create the signing key:**
   ```
   scripts\release\new-signing-key.ps1
   ```
   This saves the private key to `Documents\Reflekt release key\` and writes the public key to
   `scripts\release\update-public-key.txt`. Back the private key up offline. Without it you can't publish updates
   that existing installs accept, and anyone who has it can. Never commit it.
2. **Commit `scripts\release\update-public-key.txt`.** Builds read it (`cmake/Product.cmake`). Without it they don't
   check for updates, and Settings says so.
3. **Hand out the first updater-enabled version yourself**, as a normal download from the release page. Copies
   built before the key existed never check, so people on them install this one manually, once.

## Publishing a release

You can publish from GitHub's runners instead of your PC: the **Reflekt release** workflow does the same steps and
can code-sign the installer. See [release-on-github.md](release-on-github.md). The script below keeps working either
way.

1. Raise `REFLEKT_VERSION` in `cmake/Product.cmake`. Commit it, push it, and merge it into `main`.
2. Run:
   ```
   scripts\release\release.ps1 -Notes "What changed"
   ```
   The script:
   - checks that the version is newer than the latest release, nothing is uncommitted or untracked (apart from
     `docs\` and top-level notes such as `*.md`), HEAD is on `origin/main`, and the key matches;
   - builds Reflekt, runs the test suites, and builds the installer;
   - signs `latest.json`;
   - creates the GitHub release `v<version>` as a draft with the installer, `latest.json`, and `latest.json.sig`,
     and publishes it once all three are uploaded, so no client sees a manifest whose installer isn't there yet.

   `-DryRun` builds and signs without uploading, and only warns about the checks. `-SkipTests` skips the tests.
   `-AnyBranch` releases from a branch other than `main`.

Open copies find the release within an hour, and others when they next start. Settings → Updates → Check now finds
it at once.

The steps the script runs also work on their own: `scripts\build-installer.ps1` and
`scripts\release\publish-update.ps1`. `scripts\release\test-signing.ps1` checks, with a throwaway key, that what the
scripts sign is accepted by Reflekt's verifier.

## Another host

Any static HTTPS host works, for example a home server behind Cloudflare Tunnel:

```
build.cmd -DREFLEKT_UPDATE_URL=https://updates.<your-domain>/reflekt/latest.json
```

Upload `latest.json` and `latest.json.sig` from `build\publish\` there, after the installer. Use
`-DREFLEKT_UPDATE_URL=OFF` for a build that never checks.

## Size

`setup.exe` is about 73 MB. The manifest is under 1 KB, so hourly checks cost almost nothing. GitHub serves release
downloads from its CDN.
