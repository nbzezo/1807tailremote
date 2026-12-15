# Development, Packaging & Testing

This document covers building TailRemote from source, signing/notarizing macOS releases, and running end-to-end tests.

---

## Fork identity

The display name is **1807TailRemote**, maintained as **nbzezo**. Fork versions use
plain numeric SemVer (starting with 2.0.1); the edition and source commit are shown
separately in About. Distributed Windows files are named
`1807TailRemote-<version>-windows-x64-setup.exe` and
`1807TailRemote-<version>-windows-x64.zip`. macOS downloads use the same product prefix.
Internal executable, bundle, service, registry and data paths retain their existing
TailRemote identities so installations upgrade in place. Windows shortcuts are
replaced with 1807TailRemote shortcuts during installation.

## Updates for this fork

Windows and macOS builds default to `https://github.com/nbzezo/1807tailremote/releases/latest/download/latest.json`.
Set `TAILREMOTE_UPDATE_MANIFEST_URL` before building to override the HTTPS manifest URL;
Windows also accepts `-UpdateManifestUrl` (an explicit empty value disables Windows checks).
macOS embeds the URL in the packaged app's Info.plist before signing.

Run the Release workflow with a new version and the existing `release-signing` policy.
It builds with the current GitHub repository's manifest URL and uploads `latest.json`
alongside the installers. Publish a public, stable release to make it available to clients;
drafts are not an update channel. Existing signing requirements still apply.
The manifest contains only this repository's versioned GitHub asset URLs and SHA-256 hashes.
Cloudflare publication is optional and off by default; clients do not use it as a fallback.

Install a build with the new source manually once on machines running older builds.
Subsequent checks and upgrades use this fork. Linux package management is unchanged.

## Build from Source

### macOS
Requires Xcode Command Line Tools (Swift 5.10+) on Apple Silicon (macOS 13.0+):

```sh
./macos/install.sh
open ~/Applications/TailRemote.app
```

This builds `TailRemote.app`, installs it to `~/Applications/TailRemote.app`, and symlinks the CLI to `/opt/homebrew/bin/tailremote`.

Settings are persisted in `~/Library/Application Support/TailRemote/settings.json`.

### Windows
Requires CMake 3.24+ and Visual Studio 2022 Build Tools. See [windows/README.md](../windows/README.md) for full Windows setup and build instructions:

```powershell
.\windows\build.ps1 -Architecture x64
```

### Ubuntu / GNOME Wayland (experimental)

See [linux/README.md](../linux/README.md) for dependencies, portal permission flow,
feature limitations, and `.deb` packaging. Build and test with:

```sh
bash linux/build-ubuntu.sh
```

### Omarchy / Arch Linux
Requires CMake, Ninja, GCC, `wayland`, `wayland-protocols`, `libpipewire`, `wl-clipboard`, and `curl`:

```sh
./tailrtc/scripts/build_mbedtls_min.sh
cmake -S linux -B linux/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build linux/build
ctest --test-dir linux/build --output-on-failure
```

### Slim WebRTC Source Build (macOS Benchmark / Receiver Harness Only)
Production macOS, Windows, and Linux builds use the in-tree C `tailrtc/` engine. If you want to run the macOS head-to-head `MediaTransport` benchmark against libwebrtc M158 as a reference receiver:

```sh
# macOS: build slim WebRTC.xcframework for the reference receiver / benchmark harness
./scripts/webrtc/build-macos.sh
TAILREMOTE_WEBRTC_LOCAL_PATH=/path/to/WebRTC.xcframework swift test --package-path macos
```

---

## Packaging & Notarization (macOS Release)

To build a signed `.dmg` and `.zip` for distribution (requires a `Developer ID Application` certificate):

```sh
# One-time setup for Apple notarization credentials
xcrun notarytool store-credentials tailremote \
  --apple-id <your-apple-id> \
  --team-id <YOUR_TEAM_ID> \
  --password <app-specific-password>

# Build, sign with hardened runtime, notarize, and staple
NOTARY_PROFILE=tailremote ./macos/release.sh
```

Output artifacts are written to `macos/dist/`.

---

## End-to-End Tests

With a virtual display active on macOS, run the visual input fixture on the host:

```sh
swift tests/e2e/input-fixture.swift
```

On the viewer machine (Chrome + Node.js 22+):

```sh
HEADED=1 node tests/e2e/viewer.mjs "$HOST_URL/display/virtual" --fixture
```
