# Updates: hosting and publishing

Reflekt Studio and Reflekt Transcode check a small **signed manifest** once a day (and from Settings → Updates →
Check now). When a newer version is listed, they offer it. Install downloads `setup.exe`, checks it against the
SHA-256 in the signed manifest and runs it silently: one UAC prompt, previous options and Adobe host folders kept,
the app reopened afterwards. Premiere Pro and Media Encoder must be closed first, because they lock the exporter;
Reflekt says so.

## Why it's signed

The update server is a machine at home. If someone took it over, they could point every Reflekt install at their
own installer. To prevent that:
- Reflekt accepts a manifest only if it carries a valid ECDSA P-256 signature from **your** key. The public half is
  built into Reflekt.
- The private key never leaves your PC.
- The installer is accepted only if its SHA-256 matches the signed manifest.
- Only HTTPS addresses are accepted. Plain HTTP works only for `localhost`, for tests.

## Files on the server

```
https://updates.<your-domain>/reflekt/
  latest.json        {"product","version","released","notes","url","sha256","size"}
  latest.json.sig    base64 signature of latest.json's exact bytes
  Reflekt-0.2.0-setup.exe   (optional here: `url` can point anywhere HTTPS, e.g. GitHub Releases)
```

## One-time setup

1. **Create the signing key:**
   ```
   scripts\release\new-signing-key.ps1
   ```
   This prints the public key and saves the private key to `Documents\Reflekt release key\`. Back that folder up
   offline. Without the key you can't publish updates that existing installs accept, and anyone who has it can.
2. **Host a static folder on the Umbrel.** Any static web server app works, for example Nginx, or a custom app with
   a `docker-compose.yml` running `nginx:alpine` with a volume such as `/home/umbrel/reflekt-updates` mounted at
   `/usr/share/nginx/html/reflekt`.
3. **Make it reachable over HTTPS without opening ports:** install the **Cloudflare Tunnel** app, point a
   hostname (for example `updates.<your-domain>`) at the Nginx container, and Cloudflare provides the
   certificate. Tailscale Funnel works without a domain name, at a less friendly address.
4. **Build Reflekt with the feed:**
   ```
   build.cmd -DREFLEKT_UPDATE_URL=https://updates.<your-domain>/reflekt/latest.json -DREFLEKT_UPDATE_PUBKEY=<public key>
   ```
   Builds without these two settings don't check for updates at all; Settings says so.

## Publishing a release

1. Raise `REFLEKT_VERSION` in `cmake/Product.cmake`, build, test.
2. Build the installer:
   ```
   scripts\build-installer.ps1
   ```
   The result is `build\installer\Reflekt-<version>-setup.exe`.
3. Sign it:
   ```
   scripts\release\publish-update.ps1 -Setup build\installer\Reflekt-<version>-setup.exe -DownloadUrl https://updates.<your-domain>/reflekt/Reflekt-<version>-setup.exe -Notes "What changed"
   ```
   The files to upload are written to `build\publish\`.
4. Upload **the installer first**, then `latest.json` and `latest.json.sig`. Clients then never see a manifest whose
   download isn't there yet.

`scripts\release\test-signing.ps1` checks, with a throwaway key, that what the scripts sign is accepted by Reflekt's
verifier.

## Bandwidth

`setup.exe` is about 73 MB. The manifest is under 1 KB, so daily checks cost almost nothing. If many people download
updates, keep the installer on GitHub Releases or another CDN: set `-DownloadUrl` there, and the Umbrel serves only
the two small files.
