# Releasing from GitHub, and code signing

The **Reflekt release** workflow ([.github/workflows/release.yml](../.github/workflows/release.yml)) does on
GitHub's runners what `scripts\release\release.ps1` does on your PC: it checks the version, builds, tests, builds
`setup.exe`, signs `latest.json` with the update key and publishes the GitHub release. It has a slot for
**code-signing** `setup.exe` (Authenticode), so Windows shows a named publisher instead of "Unknown publisher";
see the free options at the end.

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

### 3. Code signing (optional)

Without it, releases are exactly as today: unsigned, and SmartScreen warns on download. The free route is
SignPath Foundation, below; the workflow already has a slot for signing (`scripts/release/codesign.ps1`).

## Code signing: free options

What matters for Reflekt: it's GPL-3 open source (with a section 7 exception for Adobe's SDK), published by one
person in Turkey, built on GitHub Actions, and its installer contains an exporter compiled against Adobe's
non-free, non-redistributable Premiere SDK headers. The SDK itself is never shipped.

There is no free way to get a certificate in **your own name**. The free programmes sign with *their* certificate,
so Windows shows their name as the publisher.

| | Cost | Fits Reflekt? | Publisher Windows shows |
|---|---|---|---|
| **SignPath Foundation** | Free | **Maybe; only they can say.** See below. | SignPath Foundation |
| OSSign (Sweden) | Free | Unlikely for now: new applications were paused in late 2026, projects need 6 months of activity, and signing runs in OSSign's own repository, not in our workflow. | Cloudyne Systems (Scheibling Consulting AB) |
| Microsoft Store | Free | No. The Store signs only MSIX packages for free, and an MSIX app can't install the exporter into Adobe's shared plug-ins folder. An EXE in the Store must already be signed. | Microsoft (Store installs only) |
| Self-signed certificate | Free | No. Windows treats it like unsigned for everyone who hasn't installed it as trusted. | none |

Paid options, for reference: Certum's open-source certificate (€49, your name; the workflow already supports it,
see the end of this page), SSL.com (an IV certificate plus their cloud signing, a few hundred dollars a year). Azure Artifact Signing takes individuals only in the US and
Canada.

### SignPath Foundation: is the Adobe SDK a blocker?

Their terms (signpath.org/terms) say:
- "The project may not contain any proprietary, non open-source component", but "you may include System Libraries
  in signed packages", as section 1 of the GPL v3 defines them. That definition covers parts of an operating system
  or compiler, not a host application's SDK, so it doesn't clearly cover Adobe's headers.
- "Binary artifacts must be built from source code in a verifiable way." Anyone can rebuild Studio, Transcode, the
  CLI and the core from this repository. The exporter needs the SDK, which only Adobe hands out, so it can't be
  rebuilt from public sources alone.
- "The project must use an OSI-approved Open Source license without commercial dual-licensing." GPL-3 with a
  linking exception is fine on that point; there is no commercial licence.

So the SDK isn't clearly allowed or clearly ruled out. Reflekt ships no Adobe code: the exporter is Reflekt's own
GPL code, compiled against Adobe's interface headers, which is what the section 7 exception in `NOTICE.md` is for.
SignPath decides each project on application, so the honest move is to describe this up front and let them rule.
If they say no only because of the exporter, they might accept signing everything else; ask.

Their other conditions, and where Reflekt stands:
- Already released, actively maintained, functionality described on the download page: yes.
- No malware, uninstall support, product name and version in the files: yes.
- "Certain verifiable reputation" for programs: Reflekt is young, so they may ask for more history first.
- Roles (authors, reviewers, approvers), all with two-factor sign-in on GitHub and SignPath. For a one-person
  project you hold all three.
- A page titled "Code signing policy" on the project's home page, with their attribution line, the roles and a
  privacy statement. Reflekt's only network traffic is the update check against GitHub, which users can turn off
  in Settings → Updates; the policy has to say that.
- Builds run on GitHub Actions and are handed to SignPath's own GitHub action; an approver (you) approves each
  signing request.

**Recommendation:** apply to SignPath Foundation (signpath.org). The policy page they require is
[code-signing-policy.md](code-signing-policy.md); the README and every release link to it. Then mention the Adobe SDK in the
application. If they accept, the workflow's packaging step sends the files to SignPath instead of `codesign.ps1`,
which is a small change once their project settings exist. If they decline, Reflekt stays unsigned.

### What unsigned means for users

Windows SmartScreen shows "Windows protected your PC" on the downloaded `setup.exe`; people click **More info**,
then **Run anyway**. For an unsigned file, SmartScreen's reputation belongs to that exact file, so every new
version starts over and warns again until enough people have run it. The update feed itself stays safe either
way: Reflekt checks every download against the signed `latest.json`. A signed installer (any of the above) carries its reputation from one release to the next
instead; since 2024 even a new certificate warns at first.

### Paid alternative: Certum (supported by the workflow, not set up)

Certum's *Open Source Code Signing in the cloud* puts your own name on the installer for €49. If you ever want it:
buy it and pass their identity check, activate it in the SimplySign phone app and keep the TOTP seed, then in the
`release` environment add secrets `CERTUM_EMAIL` and `CERTUM_OTP` and the variable `REFLEKT_CODESIGN` = `certum`.
The workflow then signs Reflekt's binaries, `setup.exe` and its uninstaller with the third-party tool
[ssign](https://crates.io/crates/ssign) and checks every signature before publishing. FFmpeg and Qt DLLs are left as
their makers shipped them, and `latest.json` is written after signing.
