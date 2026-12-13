# Releasing from GitHub, and code signing

The **Reflekt release** workflow ([.github/workflows/release.yml](../.github/workflows/release.yml)) does on
GitHub's runners what `scripts\release\release.ps1` does on your PC: it checks the version, builds, tests, builds
`setup.exe`, signs `latest.json` with the update key and publishes the GitHub release. It can also **code-sign**
`setup.exe` (Authenticode), so Windows shows a named publisher instead of "Unknown publisher".

`release.ps1` keeps working as before. Use whichever you like; both publish the same three files.

## Running it

- **Dry run** (the default): Actions → *Reflekt release* → *Run workflow*, notes filled in, *Dry run* ticked. It
  builds, tests and packages, signs `latest.json` with a throwaway key, and uploads everything as the
  `reflekt-dry-run` artifact. Nothing is published and no release secret is read.
- **Release**: same, on `main`, with *Dry run* unticked. Or: `gh workflow run release.yml -f notes="What changed" -f dry_run=false`.
  Before it, raise `REFLEKT_VERSION` in `cmake/Product.cmake` and merge that into `main`, as with `release.ps1`.
- Pull requests that change the release path get a dry run automatically, without the Premiere SDK (the exporter
  is replaced by a placeholder) and without any secret.

A release stops if: it isn't on `main`, the version isn't newer than the latest release, "Reflekt CI" hasn't
passed on that commit (the full core, Studio and Transcode tests run there; *skip_ci_check* overrides it), the
Premiere SDK is missing, or the update key doesn't match `scripts/release/update-public-key.txt`.

## One-time setup

### 1. The Premiere SDK, in a private repository

Adobe's SDK can't go in this public repository, so the workflow fetches it from a private one.

1. Create a **private** repository, e.g. `a-DuckGod/premiere-sdk`, and push your SDK folder to it (the folder
   that contains `Examples/Headers/PrSDKExport.h`; it may sit in a subfolder).
2. Create a fine-grained personal access token: *Repository access* → only that repository, *Contents* →
   read-only. Give it an expiry you'll remember.
3. In this repository, Settings → Secrets and variables → Actions:
   - **Variables** → `PREMIERE_SDK_REPO` = `a-DuckGod/premiere-sdk`
   - **Secrets** → `PREMIERE_SDK_TOKEN` = the token

Only runs you start by hand get the SDK; pull-request runs never see the token.

### 2. The update key, in a protected environment

1. Settings → Environments → **New environment** → `release`.
2. *Required reviewers*: yourself. Every release then waits for your click before it can read the key.
3. *Deployment branches and tags*: **Selected branches** → `main`.
4. *Environment secrets* → `REFLEKT_UPDATE_KEY` = the whole contents of
   `Documents\Reflekt release key\reflekt-update-key.pem` (including the `-----BEGIN/END PRIVATE KEY-----` lines).

Keep your offline backup of the key. The workflow writes it to a temporary file only for the signing step and
deletes it afterwards; GitHub hides secret values in logs. Anyone who can push workflow changes to `main` *and*
approve the `release` environment could use it, which today is only you.

### 3. Code signing (optional, recommended)

Without it, releases are exactly as today: unsigned, and SmartScreen warns on download. With it, see below.

## Code signing: which service

What matters for Reflekt: it's GPL-3 open source, published by one person in Turkey, built on GitHub Actions, and
its installer contains an exporter compiled against Adobe's (non-free, non-redistributable) Premiere SDK.

| | Cost | Fits Reflekt? | GitHub Actions |
|---|---|---|---|
| **Certum Open Source Code Signing (cloud)** | **€49** (Certum shop, Dec 2026) | **Yes.** Made for individual open-source developers; certificate reads "Open Source Developer, *your name*". Identity check with ID documents. | Cloud key (SimplySign), so no USB token. Signs unattended with [ssign](https://crates.io/crates/ssign) and two secrets. |
| Azure Artifact Signing (was Trusted Signing) | Basic tier, about $10 a month | **No, for now.** Only organizations in the US and Canada can sign up; individual sign-ups were paused (Microsoft Q&A, Oct 2025). | Excellent (official action). |
| SignPath Foundation | Free | **Unlikely.** Requires every shipped component to be under an OSI licence with no proprietary code; the exporter is built against Adobe's SDK. The publisher shown is "SignPath Foundation", not you. | Excellent (their GitHub integration). |
| SSL.com IV/OV certificate + eSigner | $129 a year + eSigner from $15 a month (about $310 a year) | Yes; individuals buy IV (individual validation). | Official, well-supported eSigner action. |

**Recommendation: Certum Open Source Code Signing in the cloud.** It's by far the cheapest option open to you, it
names you as the publisher, and it needs no hardware. If you'd rather not depend on a small one-person tool
(`ssign`, first released July 2026) to hold the signing seed, SSL.com is the well-trodden, pricier alternative,
and the workflow's `codesign.ps1` is the one place that would change.

What to expect from any certificate: since 2024, SmartScreen doesn't trust a new certificate instantly, not even
an EV one. The warning changes from "Unknown publisher" to your name at once, and it goes away as the signed
installer gets downloaded (usually a few weeks to a few months). Signing the same way every release builds that
reputation.

### Setting up Certum

1. Buy *Open Source Code Signing in the cloud* from Certum's shop and complete their identity check (ID
   documents, as their support page lists). Activation instructions come by mail.
2. Install the SimplySign app on your phone and activate the certificate. When SimplySign shows the QR code for the
   phone, keep a copy of the **TOTP seed** (the `secret=` part of the `otpauth://` link): that is `CERTUM_OTP`. It
   lets anyone sign as you, so treat it like the update key.
3. In the `release` environment (step 2 above):
   - *Environment secrets* → `CERTUM_EMAIL` (your SimplySign account e-mail) and `CERTUM_OTP` (the seed).
   - *Environment variables* → `REFLEKT_CODESIGN` = `certum`.

From the next release on, the workflow signs `reflekt_core.dll`, `ReflektStudio.exe`, `ReflektTranscode.exe`,
`reflekt-cli.exe`, `reflekt-encoder.exe`, `Reflekt.prm`, `setup.exe` and its uninstaller, with a Certum timestamp,
and checks every signature before it publishes. FFmpeg and Qt DLLs are left as their makers shipped them.
`latest.json` is written after signing, so its SHA-256 is the signed installer's.

To sign on your PC instead: install `ssign`, set the same three environment variables, and run
`scripts\release\ci-package.ps1` (it's what the workflow runs) or `scripts\release\codesign.ps1 <files>`.
