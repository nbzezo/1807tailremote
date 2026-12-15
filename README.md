<div align="center">

<img src="docs/assets/logo.png" width="88" height="88" alt="1807TailRemote" />

# 1807TailRemote

**Native remote desktop with a browser viewer, over Tailscale or LAN / VPN.**

Maintained by **nbzezo**. Developed from **[TailRemote by Lewis Orton](https://github.com/LewisOrton/tailremote)**.

[Download this fork](https://github.com/nbzezo/1807tailremote/releases) · [Changelog](CHANGELOG.md) · [Windows guide](windows/README.md) · [Ubuntu GNOME guide](linux/README.md)

</div>

## Origin and project status

1807TailRemote is a fork of **LewisOrton/tailremote**, based on the upstream **v2.0.0-era codebase**, including upstream changes through commit [`238a315f4b2677b9996216ebeada0f656ce79910`](https://github.com/LewisOrton/tailremote/commit/238a315f4b2677b9996216ebeada0f656ce79910) (2026-12-14). The native hosts, TailRTC WebRTC engine, TailHTTP servers, browser viewer, and original design come from that project. Fork-specific work is maintained in [nbzezo/1807tailremote](https://github.com/nbzezo/1807tailremote).

The current version recorded in this checkout is **2.0.3**; see [CHANGELOG.md](CHANGELOG.md). A version in source does not guarantee that every platform has a published binary: check the assets on the fork's release page.

- **Windows 10 / 11 x64:** the main focus of this fork, with Vietnamese UI, individual-window remoting, automatic resolution fitting, easier Tailscale setup, and HTTPS port conflict handling.
- **macOS 13+ Apple Silicon:** native upstream host retained, with fork-owned update downloads and the revised update schedule.
- **Arch Linux / Hyprland (Omarchy), x86_64:** the upstream Linux backend and package build remain available.
- **Ubuntu 24.04+ / GNOME Wayland:** experimental portal backend and source-built `.deb`. Compilation and mock portal contracts are tested; physical GNOME streaming/audio with a real GPU still needs end-to-end validation. This is not yet a validated replacement for the Hyprland backend.

The upstream website, translated READMEs under `docs/i18n/`, diagrams, and benchmark reports describe the original project and may not reflect this fork. Upstream package sizes and benchmark results are **not measurements of 1807TailRemote builds**.

## Compared with the original TailRemote

This comparison uses the upstream snapshot above, rather than claiming to track upstream's latest development. Fork additions are documented in the [changelog](CHANGELOG.md).

| Area | Original TailRemote at the fork baseline | 1807TailRemote |
| :--- | :--- | :--- |
| Core streaming | Native macOS, Windows, Hyprland hosts; TailRTC, HEVC/H.264, Opus, browser viewer | Inherited; no separate claim of higher FPS or lower latency than upstream |
| Vietnamese and language selection | Nine locales; automatic language detection | Vietnamese added to the web viewer, Windows host and installer; saved language picker in viewer and Windows tray |
| Windows application windows | Monitor-oriented desktop sharing | Select an individual window, follow movement/resizing, switch to active dialogs, report minimized/closed windows |
| Windows auto-fit resolution | Manual display controls and Match screen | Automatically choose an available monitor mode for viewer size/orientation; manual selection pauses auto-fit; restore after last viewer disconnects |
| Windows idle sleep | Awake during active sessions | Additional opt-in keep-awake setting while waiting for a connection, off by default |
| Windows Tailscale installation | Separate installation prerequisite | Panel can download and verify the Tailscale installer, then open setup; user sign-in is still required |
| Windows HTTPS port | Default `7443` | Try `7443`, `8443`, `9443`, `10443`; preserve other services and reuse the selected mapping; discover alternate ports |
| Update source | Upstream release infrastructure | Fork GitHub Releases and `latest.json` by default on Windows/macOS; build-time override available |
| Update schedule | Existing upstream polling | On launch and daily at 09:00 local time on Windows/macOS, with a catch-up check after wake |
| Ubuntu GNOME Wayland | No GNOME portal backend in this baseline | Experimental XDG Desktop Portal + PipeWire backend, Debian packaging, user service and portal contract tests |
| Hardening and validation | Existing upstream security and tests | Windows CSP, stricter direct-network cookie, bounded failed-passcode tracking, constant-time download-token comparison, TailRTC fuzz targets and additional viewer tests |
| Branding | TailRemote / Lewis Orton | 1807TailRemote / nbzezo, with upstream attribution in About |

Virtual displays, remote unlock, audio, clipboard and file transfer depend on the host platform. Windows additions do not imply the same capability on macOS or GNOME.

## Quick Start

Ask your agent to install this fork:

```text
Read https://github.com/nbzezo/1807tailremote and its SKILL.md. Install
1807TailRemote from nbzezo/1807tailremote Releases using the instructions
and platform limitations for this operating system.
```

| Platform | Requirements | Download / installation |
| :--- | :--- | :--- |
| **Windows** | Windows 10 / 11, x64 | [Installer](https://github.com/nbzezo/1807tailremote/releases/latest/download/1807TailRemote-windows-x64-setup.exe) / [Portable ZIP](https://github.com/nbzezo/1807tailremote/releases/latest/download/1807TailRemote-windows-x64.zip) |
| **macOS** | macOS 13+, Apple Silicon | [DMG](https://github.com/nbzezo/1807tailremote/releases/latest/download/1807TailRemote-arm64.dmg) |
| **Omarchy** | Arch Linux / Hyprland, x86_64 | [Release assets](https://github.com/nbzezo/1807tailremote/releases) / `sudo pacman -U tailremote-*.pkg.tar.zst` |
| **Ubuntu GNOME (experimental)** | Ubuntu 24.04+, GNOME Wayland, supported GPU encoder | [Build a Debian package from source](linux/README.md#build-and-install) |

Download links require the matching asset to be published. Check each release for package sizes and signing status.

1. Download from **[1807TailRemote Releases](https://github.com/nbzezo/1807tailremote/releases)**. Windows assets use `1807TailRemote-<version>-windows-x64-setup.exe` or the portable `.zip`; macOS assets use `1807TailRemote-<version>-arm64.dmg` when published. Do not use upstream downloads if you want this fork's additions.
2. Install on the machine to control. On Windows, run the installer or extract the portable archive and launch `TailRemote.exe`. On macOS, install the app and grant Screen Recording and Accessibility permissions. For Linux, follow the build instructions below.
3. Connect both devices to your tailnet and enable HTTPS certificates in the [Tailscale DNS settings](https://login.tailscale.com/admin/dns), or select **LAN / VPN** mode for a reachable private network.
4. Open the **URL shown by the host**, or scan its QR code, in a browser on the viewing device. No separate TailRemote viewer app is required. Codec support depends on the browser, GPU and drivers; HEVC and 120fps are not guaranteed on every device.

On Windows, the HTTPS URL may use `7443`, `8443`, `9443`, or `10443`. Always use the displayed address. Older clients that only discover `7443` may need that address entered manually. Tailnet grants/firewalls must permit the selected TCP port and WebRTC peer-to-peer UDP traffic. See [Windows port handling](windows/README.md#tailscale-https-port-conflicts).

For Ubuntu GNOME, run the host as the logged-in desktop user and approve screen/input sharing locally. The backend does **not** support unattended login/unlock, headless operation, Xorg, virtual monitors or changing host resolution. It requires a supported hardware encoder and has no software encoding fallback. See the [feature audit and validation checklist](linux/README.md).

## How It Compares

This is a comparison of intended workflows, not a performance benchmark or a pricing matrix. Product capabilities and editions change; consult the linked official documentation.

| Tool | Main workflow | How this fork differs |
| :--- | :--- | :--- |
| **1807TailRemote** | Control your own reachable machines through a browser over Tailscale or LAN/VPN | Native host; Vietnamese UI and Windows conveniences; experimental GNOME support |
| **[Original TailRemote](https://github.com/LewisOrton/tailremote)** | Same native-host/browser-viewer architecture | This fork adds the changes listed above; the core streaming technology is inherited |
| **[TeamViewer](https://www.teamviewer.com/en/) / [AnyDesk](https://anydesk.com/en)** | Remote access, IT support and managed deployments | This fork expects an existing tailnet or reachable private network and does not provide a comparable managed support platform |
| **[RustDesk](https://rustdesk.com/)** | Open-source remote access with self-hosted server options | This fork uses a browser viewer and Tailscale/LAN reachability rather than requiring deployment of a RustDesk server |
| **[Parsec](https://parsec.app/)** | Low-latency remote desktop for work and games | This fork focuses on browser-based desktop control and private-network access |
| **[Moonlight + Sunshine](https://moonlight-stream.org/)** | Game streaming with a dedicated client and host | This fork focuses on desktop control, clipboard and file transfer; it does not implement HDR, 4:4:4 or gamepad streaming |

No comparative installer sizes, latency rankings, or blanket browser/codec claims are asserted here without measurements for the relevant build and configuration.

## Under the Hood

<div align="center">
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/arch-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="docs/assets/arch-light.svg" />
  <img src="docs/assets/arch-dark.svg" width="900" alt="TailRemote zero-relay P2P architecture: any browser connects directly to the macOS, Windows, or Omarchy host via WebRTC DTLS/SRTP over Tailscale WireGuard or LAN with no cloud server" />
</picture>
<br /><br />
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/stack-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="docs/assets/stack-light.svg" />
  <img src="docs/assets/stack-dark.svg" width="900" alt="TailRemote zero-framework native stack: ScreenCaptureKit, DXGI, and Hyprland capture; VideoToolbox, NVENC/AMF/QSV, and VA-API HEVC encoding; and custom TailRTC without Electron or Qt" />
</picture>
</div>

These upstream diagrams illustrate the inherited macOS, Windows and Hyprland architecture. The experimental GNOME backend uses XDG Desktop Portal and PipeWire instead of Hyprland capture/input protocols.

- **Native hosts:** AppKit/Swift on macOS, Win32/Direct2D/C++ on Windows, C11/Wayland on Linux. No Electron or Qt host runtime.
- **[TailRTC](tailrtc/README.md):** in-tree C WebRTC transport, HEVC/H.264 video, Opus audio and data channels. Hardware encoding availability varies by OS and GPU.
- **Browser viewer:** desktop and touch controls, clipboard, file transfer, stream settings and diagnostics. Vietnamese is selectable under **Stream → Language**.
- **Platform-specific features:** native macOS virtual displays, optional Windows virtual display driver and unlock helper, and Hyprland headless displays. GNOME portal support has the limitations stated above.

### `TailRTC` vs. Google `libwebrtc` Benchmark

**Upstream reference results** reproduced from [the original README](https://github.com/LewisOrton/tailremote#tailrtc-vs-google-libwebrtc-benchmark). These describe upstream commit `55cca6c`, not a benchmark run of 1807TailRemote or a comparison against original TailRemote.

Measured on Apple M3 Pro (`macOS 27.2`, `swift test -c release`, commit `55cca6c`) on a high-entropy modern desktop workload (`1440p120 HEVC`, `4K60 HEVC`, and impaired `1440p60`), driving both Google `libwebrtc` and `TailRTC` into the same black-box `libwebrtc` receiver through a seeded UDP network-impairment proxy (full details in [upstream benchmark methodology](https://github.com/LewisOrton/tailremote/blob/main/tailrtc/README.md)):

<div align="center">
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/bench-tailrtc-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="docs/assets/bench-tailrtc-light.svg" />
  <img src="docs/assets/bench-tailrtc-dark.svg" width="900" alt="TailRTC vs. Google libwebrtc Release benchmark on Apple M3 Pro: -87% 1440p120 HEVC steady p99 latency (11.7 vs 87.3 ms, 120.3 fps, 0 drops), -84% 4K60 HEVC full p99 (23.9 vs 151.2 ms, 60.0 fps, 0 drops), -92% congestion step p95 latency (126 vs 1,723 ms), 8.2x FPS under 3% loss + 80 ms RTT, and -96% binary footprint (0.49 MB vs 12.1 MiB)" />
</picture>
</div>

<details>
<summary>View exact TailRTC vs. libwebrtc benchmark numbers</summary>

| Workload (Apple M3 Pro, Release) | TailRTC | Google libwebrtc | Delta |
| --- | ---: | ---: | ---: |
| 1440p120 HEVC · Steady p99 (120.3 fps, 0 vs 20 drops) | **11.7 ms** | 87.3 ms | **-87%** |
| 1440p120 HEVC · Full p99 (351/351 vs 341/361 decoded) | **33.4 ms** | 159.8 ms | **-79%** |
| 4K60 HEVC · Full p99 (60.0 fps, 0 vs 11 drops) | **23.9 ms** | 151.2 ms | **-84%** |
| 1440p60 Step 20→4→15 Mbps · p95 (139 vs 2,930 drops) | **126 ms** | 1,723 ms | **-92%** |
| 1440p60 H.264 Clean LAN (0 drops) | **60.0 fps** | 0.5 fps | **120×** |
| 1440p60 · 3% Loss + 80 ms RTT (0 queue drops) | **39.6 fps** | 4.8 fps | **8.2×** |
| 79.8 KiB DataChannel Ordered Delivery (SCTP) | **26.9 ms** | 30.3 ms | **-11%** |
| Binary Footprint (signed `.dmg` vs `WebRTC.framework`) | **0.49 MB** | 12.1 MiB | **-96%** |


</details>

### `TailHTTP` Benchmark (macOS, Windows & Linux)

**Upstream reference results** reproduced from [the original README](https://github.com/LewisOrton/tailremote#tailhttp-benchmark-macos-windows--linux). Loopback HTTP throughput does not measure full remote-desktop latency or validate this fork's GNOME capture backend.

All three hosts replace third-party HTTP libraries (`FlyingFox 0.27.1` on macOS, `cpp-httplib 0.20.1` on Windows, and `GNU libmicrohttpd 1.0.11` on Linux) with purpose-built RFC 9112 HTTP/1.1 servers (`TailHTTP`, zero external HTTP dependencies) verified against black-box contract tests:

<div align="center">
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/bench-tailhttp-dark.svg" />
  <source media="(prefers-color-scheme: light)" srcset="docs/assets/bench-tailhttp-light.svg" />
  <img src="docs/assets/bench-tailhttp-dark.svg" width="900" alt="TailHTTP 3-OS loopback benchmark: macOS vs FlyingFox 0.27.1 (1,901 MiB/s download, 4.25x faster chunked upload, -97% peak RAM), Windows vs cpp-httplib 0.20.1 (715 MiB/s download, 6.46x faster concurrent API, -89% peak RAM), and Linux vs GNU libmicrohttpd 1.0.11 (3,750 MiB/s download, 325.6k req/s 32-client keep-alive, -57% peak RAM, -90% binary size)" />
</picture>
</div>

<details>
<summary>View exact TailHTTP loopback benchmark numbers (macOS · Windows · Linux)</summary>

| Platform & Baseline | Metric | TailHTTP | Baseline | Delta |
| --- | --- | ---: | ---: | ---: |
| **macOS** (M3 Pro, vs. FlyingFox 0.27.1) | 256 MiB Download | **1,901 MiB/s** | 1,163 MiB/s | **1.63×** |
| **macOS** | 256 MiB Upload | **1,025 MiB/s** | 528 MiB/s | **1.94×** |
| **macOS** | 64 MiB Chunked Upload | **513 MiB/s** | 121 MiB/s | **4.25×** |
| **macOS** | 256 MiB Peak RAM | **8.3 MiB** | 267.8 MiB | **-97%** |
| **macOS** | Stripped Binary | **1.47 MiB** | 2.28 MiB | **-35%** |
| **Windows** (i9-14900K, vs. cpp-httplib 0.20.1) | 256 MiB Download | **715 MiB/s** | 388 MiB/s | **1.84×** |
| **Windows** | 256 MiB Upload | **697 MiB/s** | 568 MiB/s | **1.23×** |
| **Windows** | Concurrent API + 256 MiB | **10.2k req/s** | 1.57k req/s | **6.46×** |
| **Windows** | 256 MiB Peak RAM | **30.8 MiB** | 283.4 MiB | **-89%** |
| **Windows** | 32-Client Keep-Alive | **16.8k req/s** | 14.7k req/s | **+15%** |
| **Linux** (Ryzen 5 4600H, vs. libmicrohttpd 1.0.11) | 256 MiB Download | **3,750 MiB/s** | 3,281 MiB/s | **+14%** |
| **Linux** | 256 MiB Upload | **2,929 MiB/s** | 2,561 MiB/s | **+14%** |
| **Linux** | 64 MiB Chunked Upload | **2,189 MiB/s** | 1,791 MiB/s | **+22%** |
| **Linux** | Concurrent API + 256 MiB | **216.9k req/s** | 181.7k req/s | **+19%** |
| **Linux** | 32-Client Keep-Alive (p99 0.35 vs 0.43 ms) | **325.6k req/s** | 277.7k req/s | **+17%** |
| **Linux** | 256 MiB Peak RAM | **2.62 MiB** | 6.14 MiB | **-57%** |
| **Linux** | Stripped Binary | **26.4 KiB** | 260.2 KiB | **-90%** |


</details>

## Build from source

```sh
# macOS: Swift 5.10+ / Xcode Command Line Tools
./macos/install.sh
open ~/Applications/TailRemote.app
```

```powershell
# Windows: CMake 3.24+ / Visual Studio 2022 C++ Build Tools
.\windows\build.ps1 -Architecture x64
```

```sh
# Arch / Hyprland: CMake, Ninja, Wayland, PipeWire and GPU dependencies
./tailrtc/scripts/build_mbedtls_min.sh
cmake -S linux -B linux/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build linux/build

# Ubuntu GNOME: install prerequisites listed in linux/README.md first
bash linux/build-ubuntu.sh
sudo apt-get install ./.build/ubuntu-gnome/tailremote_*.deb
```

See [development and validation](docs/DEVELOPMENT.md), [Windows build/tests](windows/README.md), and [Ubuntu prerequisites, permissions and tests](linux/README.md). Windows/macOS update checks use this fork's release manifest by default; signing/notarization depends on the release build configuration.

## CLI and agents

The inherited [SKILL.md](SKILL.md) describes the CLI and platform setup. Check download URLs and publisher expectations against this fork before using upstream installation instructions.

```sh
tailremote status       # Diagnostics, displays, sessions and peers
tailremote start        # macOS / Windows; Linux uses: tailremote up
tailremote stop         # macOS / Windows
```

On Linux, an enabled user service can be stopped with `systemctl --user stop tailremote-host.service`.

## Star History

Track this fork and the original project separately:

[![1807TailRemote and original TailRemote star history](https://api.star-history.com/svg?repos=nbzezo/1807tailremote,LewisOrton/tailremote&type=Date)](https://www.star-history.com/#nbzezo/1807tailremote&LewisOrton/tailremote&Date)

The chart shows each repository separately; upstream stars are not attributed to this fork.

## Issues, credits and license

Report fork-specific bugs in **[nbzezo/1807tailremote Issues](https://github.com/nbzezo/1807tailremote/issues)** with the version, platform, reproduction steps and sanitized diagnostics. See [known technical debt](docs/TECH_DEBT.md) for remaining work.

Original TailRemote and its core components were created by **[Lewis Orton](https://github.com/LewisOrton/tailremote)**. Fork development and maintenance: **[nbzezo](https://github.com/nbzezo)**. The [upstream website and documentation](https://tailremote.com) and [support link](https://buymeacoffee.com/lewisorton) belong to the original project.

[AGPL-3.0](LICENSE) · [Security](SECURITY.md) · [Third-party licenses](THIRD_PARTY_LICENSES.md)
