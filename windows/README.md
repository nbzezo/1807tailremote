# Windows host

Install via the single-file `1807TailRemote-<version>-windows-x64-setup.exe` installer (or extract the portable `.zip` and run `TailRemote.exe` in the signed-in desktop session). Install Tailscale, connect it to the tailnet and enable HTTPS (or switch to LAN / VPN mode). The native Win32 panel uses the Windows system libraries. The tray menu opens the panel, picks the interface language (**Language** → **Follow System** or a specific language, saved in `%LOCALAPPDATA%\TailRemote\settings.json`), or quits the host. Use the HTTPS address shown in the panel on another tailnet device.

The product is displayed as **1807TailRemote**, with publisher **nbzezo**.
Open **About 1807TailRemote** from the tray menu for the version, source commit and attribution.

### Tailscale HTTPS port conflicts

The Windows host tries `7443`, `8443`, `9443`, then `10443`, skipping existing Tailscale Serve/Funnel configurations and local TCP listeners. It reuses an existing private TailRemote mapping after restart, even when `7443` becomes free. Other services are left unchanged; if all four ports are occupied, setup reports an error.

The panel URL and QR code use the selected port. Updated Windows clients discover these ports automatically, including reverse-control checks and Wake-on-LAN relays. Older clients that only discover `7443` must open the host's displayed URL manually, or upgrade. Tailnet ACLs/grants must permit the selected TCP port for viewers; this feature does not change those policies.

## Command-line build

Use PowerShell, CMake 3.24+, Visual Studio 2022 C++ Build Tools with the target architecture and a recent Windows 10/11 SDK. The IDE is optional. The build script verifies downloaded SDKs and headers and writes intermediate files under LocalAppData/TailRemoteBuild.

```powershell
.\windows\build.ps1 -Architecture x64
```

### Automatic updates

Builds default to this fork's GitHub Releases manifest: `https://github.com/nbzezo/1807tailremote/releases/latest/download/latest.json`. Pass `-UpdateManifestUrl` to choose another HTTPS manifest, or an explicit empty string to disable update checks and hide **Check for Updates…**.

```powershell
.\windows\build.ps1 -Architecture x64 -UpdateManifestUrl https://updates.example.com/latest.json
```

`build.ps1` also reads the `TAILREMOTE_UPDATE_MANIFEST_URL` environment variable, and the release workflow derives the URL from the current GitHub repository. The manifest format is produced by `scripts/generate-latest-json.mjs`.

No MSYS2, MinGW, or FFmpeg toolchain is required - hardware encoding uses native Windows Media Foundation directly with zero third-party DLLs, and media transport uses the in-tree C TailRTC core.

The host advertises hardware H.265 (HEVC Main Level 5.2) alongside H.264 when a low-latency hardware HEVC encoder is verified at startup, and selects the requested or preferred codec at session startup. It samples encoders available on the capture adapter, tests other adapters when the local choices miss the frame deadline, and falls back to H.264 (with software Media Foundation as last resort) when hardware HEVC is unavailable. The browser can receive WASAPI loopback audio via TailOpus (in-tree RFC 6716 CELT encoder). Encoder availability depends on the GPU driver and installed media components. Windows N editions require the appropriate media components. Desktop Duplication provides the main capture path. The optional monitor/window capture fallback uses Windows Graphics Capture interop available from Windows 10 version 1903. In Display, choose a supported physical resolution or match the viewer's pixel dimensions. Windows keeps the current DPI scaling. Restore returns to the original mode, and closing the last viewer restores temporary changes after a three-second grace period. Virtual displays are supported via 1-click guided installation of the open-source Windows Virtual Display Driver (with Cloudflare R2 mirror and SHA-256 verification).

## Tests

Pass `-UnitTests` (or `-Tests`) when building to compile the Windows CTest unit test suite, then run `ctest` from the build directory:

```powershell
.\windows\build.ps1 -Architecture x64 -UnitTests
ctest --test-dir "$env:LOCALAPPDATA\TailRemoteBuild\build-x64" -C Release --output-on-failure
```

Pass `-HttpTests` to build `tailremote-http-test.exe` for the raw TCP HTTP contract suite in `tests/windows/test_http_contract.py`.

To run the native Win32 panel UI smoke test in an interactive Windows session, run `tests/gui/windows_ui_smoke.ps1`.

## Keep awake while waiting

Right-click the TailRemote system tray icon and toggle **Keep awake while waiting for connections**.
This is **off by default**. The choice is saved in the shared machine settings and applies to both
portable and service hosts within about one second, without restarting. When enabled, the host
prevents automatic idle sleep while running; the display may still turn off while waiting.
Turning it off restores normal idle sleep behavior, except during an active remote session.
Exiting the host releases its power request. Manual Sleep and the configured lid-close action
still apply. Keeping a laptop awake on battery increases power consumption.

### Quick Tailscale setup

When Tailscale is missing, the host panel shows **Install Tailscale**. Clicking it downloads the latest stable Windows installer from Tailscale, verifies its Authenticode signature, and opens setup with the Windows administrator prompt. The panel stays responsive and disables the button until setup exits. After installation, sign in through Tailscale; the host continues checking the connection automatically. Download, signature, and setup errors allow retrying.
