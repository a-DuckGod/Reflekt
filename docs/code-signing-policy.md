# Code signing policy

**Status:** Reflekt has applied to the SignPath Foundation for free code signing. Until it's accepted, Reflekt's
releases are not code-signed, and Windows SmartScreen may warn when you run the installer (click **More info**,
then **Run anyway**). This page will say when signing starts.

Free code signing provided by [SignPath.io](https://signpath.io), certificate by
[SignPath Foundation](https://signpath.org).

## What gets signed

Once signing is in place, each Windows release signs the files built from this repository's source:

- the installer, `Reflekt-<version>-setup.exe`, and its uninstaller;
- `reflekt_core.dll`, `ReflektStudio.exe`, `ReflektTranscode.exe`, `reflekt-cli.exe` and `reflekt-encoder.exe`.

Third-party files are shipped as described in [NOTICE.md](../NOTICE.md) and are not signed by Reflekt: the FFmpeg
DLLs (built by BtbN's public scripts; Reflekt renames them and patches their import names with
[`scripts/rename-ffmpeg.ps1`](../scripts/rename-ffmpeg.ps1), which is part of this repository), the Qt DLLs, and
Microsoft's DirectX Shader Compiler DLLs that Qt deploys.

The Premiere Pro / Media Encoder exporter, `Reflekt.prm`, is Reflekt's own GPL code, but it is compiled against
Adobe's Premiere Pro C++ SDK headers, which Adobe doesn't allow anyone to redistribute (see the section 7 exception
in [NOTICE.md](../NOTICE.md)). Whether it is signed depends on SignPath Foundation's decision. The encoding itself
happens in `reflekt_core.dll`, or optionally in the separate `reflekt-encoder.exe` process, and neither uses the
Adobe SDK.

## How releases are built

Releases are built, tested and packaged by the [Reflekt release](../.github/workflows/release.yml) workflow on
GitHub-hosted runners, from a commit on `main` that has passed [Reflekt CI](../.github/workflows/ci.yml). Every
release, and every signing request, has to be approved by an approver. Signed releases are built only this way,
never on a personal computer.

## Team roles

- Committers and reviewers: [a-DuckGod](https://github.com/a-DuckGod)
- Approvers: [a-DuckGod](https://github.com/a-DuckGod)

Everyone in these roles uses two-factor sign-in on GitHub and on SignPath.

## Privacy

Reflekt has no accounts, no telemetry and no crash reporting. Logs stay on your PC, in
`%LOCALAPPDATA%\Reflekt\logs\`. Reflekt connects to other systems only in these cases:

- **Update checks (on by default).** Reflekt Studio and Reflekt Transcode download a small signed file,
  `latest.json`, from this repository's GitHub releases shortly after they start and then hourly, and download the
  new installer from there when there's an update. Nothing about you or your PC is sent beyond what any download
  from GitHub involves, and GitHub's privacy statement applies to those downloads. To stop the automatic checks, turn off **Settings → Updates → Check for updates
  automatically**; Reflekt then checks only when you click **Check now**. See [docs/updates.md](updates.md).
- **The assistant's online AI (off by default).** If you turn on **Settings → Assistant → Use free online AI**, the
  description you type and your graphics card model are sent to OVHcloud's free AI models
  (`oai.endpoints.kepler.ai.cloud.ovh.net`), or to Kilo's free models (`ai-gateway.kilo.ai`) when OVHcloud is busy. No
  files, paths or names are sent. Those services
  handle the text under their own terms and may keep or learn from it. With the setting off, the assistant works
  offline.
- **Streaming outputs you set up.** A preset can send video to an RTMP, SRT or UDP address. Reflekt connects only
  to the addresses you enter.

The installer makes no network connections.
