# Changelog

All notable changes to TailRemote are documented in this file.
Each release section is the single source of truth for GitHub Release notes (extracted via `python3 scripts/extract-changelog.py <version>`).

## Unreleased

## v2.0.6 (2026-12-16)

### Highlights
- Windows My Devices discovers TailRemote computers on the local network independently of Tailscale and merges duplicate routes.
- Request access while sharing is off, approve on the receiving computer, and optionally remember permission for future connections.
- Manage trusted devices, revoke access, pause connections, add a computer by IP, and wake remembered LAN computers.
- LAN connections use HTTPS with certificate pinning and Windows-protected stored credentials.

### Validation and limitations
- Windows x64 Release build and all 19 automated tests passed.
- Physical two-computer multicast, firewall, WebRTC, clipboard, file transfer and live network-switch checks remain unverified.
- LAN discovery is enabled by default. Accepting a request can enable global sharing, which stays enabled after disconnect. Commercial-release hardening is tracked in docs/TECH_DEBT.md.

## v2.0.5 (2026-12-15)

### Highlights
- Windows window sharing uses the signed-in user's capture bridge when Remote Unlock is active. Losing the selected window never switches capture to the desktop.
- Compatible window switches reuse WebRTC. The viewer pauses input while switching and reconnects if the switch times out.
- Connection diagnostics show elapsed times for offer, answer, RTC connection and first video frame. Direct Network prioritizes Wi-Fi and gateway-backed Ethernet adapters.
- Typing modes are grouped in a compact toolbar menu.

## v2.0.4 (2026-12-15)

### Highlights
- **Mobile connection recovery**: Show the selected computer and window, readable connection progress, and retry/window-selection actions after 20 seconds without a picture. Technical ICE information is available under connection details; compatibility mode offers H.264 at a lower bitrate.
- **Compact mobile controls**: Group secondary controls under Tools and hide the mouse dock and keyboard controls until the connection is ready. Add an accessible name to the display selector and show the selected window in the session menu.
- **Ubuntu GNOME testing guide**: Include a standalone Vietnamese installation and testing guide with 15 checks, known limitations, and a report template.

### Fixes
- **Mobile codec probing**: Bound each decoder capability check so an unresponsive or synchronously failing browser API cannot indefinitely block the WebRTC offer. Timed-out probes are not cached as unsupported.
- **Vietnamese typing**: Include automatic host/browser input routing and preserve Android IME context when replacing Vietnamese syllables, including incremental accent corrections.

### Validation
- 88 JavaScript tests passed locally, including stalled decoder probes, startup recovery independent of RTC statistics, and Vietnamese input regressions.
- Direct verification on the affected mobile device is still required. Ubuntu GNOME capture/audio with a physical GPU remains experimental.

## v2.0.3 (2026-12-15)

### Fixes
- **Windows Tailscale HTTPS port conflicts**: Automatically use `8443`, `9443`, or `10443` when `7443` is occupied, without replacing existing services. Reuse the selected mapping after restart, update the displayed URL/QR code, and discover alternate ports for desktop connections, reverse-control checks, and Wake-on-LAN relays.

## v2.0.2 (2026-12-15)

### Highlights
- **Experimental Ubuntu GNOME host**: XDG Desktop Portal screen capture through PipeWire, portal mouse/keyboard input, clipboard when supported, permission cancellation/revocation handling, a Debian package, a user systemd service, and Ubuntu CI. Physical GNOME streaming/audio with a GPU is not yet validated; virtual displays, headless operation, and login-screen unlock are not supported by this backend.

### Fixes
- **Host update schedule (Windows and macOS)**: Check on launch and once daily at 09:00 local time, including one catch-up check after wake. Device refresh and new connections no longer trigger 30-minute checks. Manual update controls remain available.

## v2.0.1 (2026-12-15)

### Highlights
- **Windows quick Tailscale setup**: When Tailscale is missing, the host panel downloads the latest stable installer, verifies its Authenticode signature, and opens setup with the Windows administrator prompt. Includes download, verification, and installation states and retry after failure.
- **1807TailRemote branding**: Display names, Windows installer metadata, shortcuts, and release filenames now identify the nbzezo fork. Version 2.0.1 adds About details with the source commit and upstream attribution while preserving existing installation and data identities.
- **Web viewer language picker & Vietnamese**: Choose the interface language under **Stream → Language** instead of always following the browser/system language; the choice is saved per browser and **System** restores automatic detection. Adds Vietnamese (Tiếng Việt) as the 10th web viewer locale.
- **Windows host language menu & Vietnamese**: Right-click the tray icon → **Language** to choose **Follow System** or a specific language for the tray menu and control panel; the choice is saved in `settings.json` and the open panel switches within a couple of seconds. The Windows host and installer now include Vietnamese.
- **Auto-fit resolution (Windows)**: When a viewer opens, the Windows host's monitor switches to the listed resolution that best fills the viewer window (and again after the window is resized or rotated), so there are fewer black bars. Only modes the monitor already offers are used; the original resolution returns when the last viewer disconnects. Picking a resolution by hand pauses it, and **Display → Auto-fit resolution** turns it off.
- **Fork-owned updates (Windows and macOS)**: Builds now use `nbzezo/1807tailremote` GitHub Releases by default, with a build-time manifest URL override. The release workflow publishes `latest.json` alongside installers and derives the update source from its own repository. Update manifests no longer include the upstream download mirror.
- **Windows application-window remote**: Choose an individual window in Display, fit it to the viewer, and follow window movement and resizing. The viewer offers a switch to active dialogs and reports closed or minimized windows; window input is gated on focus and pointer targeting.

### Security
- **Windows: Content-Security-Policy on the viewer page**: Every `index.html` response carries a strict CSP with a fresh per-response script nonce (`script-src 'self' 'nonce-…'`, `object-src 'none'`, `frame-ancestors 'none'`).
- **Windows: Direct Network cookie is `SameSite=Strict`**, matching the Linux host.
- **Windows: bounded passcode-failure tracking**: At most 256 source addresses are tracked; expired and then least-recent entries are evicted, so an address flood cannot grow the table.
- **Windows: constant-time download-token comparison.**
- **TailRTC fuzzing**: libFuzzer targets for SDP, STUN, RTCP/TWCC, and SCTP run in CI on every change.

### Fixes
- **Web viewer**: Seven connection, Wake-on-LAN, relay, and upload messages no longer fall back to English in non-English locales; the on-screen keyboard button now has a real accessible label instead of the raw `toolbar.keyboard` key. A new test keeps every locale in step with English.
- **Web viewer**: Phones and tablets keep the screen awake while the stream plays; full screen now locks all keys so browser shortcuts such as Ctrl+W reach the remote desktop.

## v2.0.0 (2026-12-12)

### Highlights
- **Native Linux / Omarchy (Arch Linux & Hyprland) host**: Pure-C11 host packaged as a `~293 KB` Arch `.pkg.tar.zst` with a native Wayland control panel, hardware VA-API (AMD & Intel) and NVENC H.264/HEVC encoding, PipeWire Opus stereo audio, virtual displays, Wayland drag-and-drop and clipboard sync, automatic DPMS display wake and sleep inhibit, Wake-on-LAN (`/api/wake`), and automatic `ufw` `tailscale0` rule setup on package install.
- **Cross-platform file drag-and-drop & clipboard polish**: Seamless file drag-and-drop, file-manager drop targeting, and clipboard sync across macOS, Windows, and Linux.
- **Streaming, TailHTTP & visual polish**: Streaming and latency improvements, TailHTTP static file and bundled web asset optimizations, automatic system and browser language detection across all 9 locales, updated 3D app icons, and mobile touch viewer refinements (one-handed mouse dock hold-and-slide drag, responsive dock scaling, grouped arrow keys, **Maxxing** and **Data Saver** stream modes, and compact WebRTC stats in **Copy for AI** diagnostics).
- **Reliability & updates**: Windows GPU-less VM software capture and H.264 fallback, more reliable automatic Windows Firewall setup across all network profiles, independent per-platform update version tracking, and improved Hub window stability across platforms.

## v1.2.2 (2026-12-10)

### Fixes
- **macOS launch crash fix**: Fixed an Objective-C runtime crash (`SIGABRT`) that could occur when opening or resizing the TailRemote Hub window in `v1.2.1`. Windows binaries are unchanged from the signed `v1.2.1` release.

## v1.2.1 (2026-12-10)

### Highlights
- **Both installers back under 500 KB**: Trimmed binary and packaging overhead across both platforms and added a strict `< 500 KB` CI size gate on every release.
- **Windows hardware encoder sharpness & bitrate control**: Improved NVIDIA NVENC, Intel Quick Sync, and AMD AMF rate control and post-scroll text refinement across 1080p, 1440p, and 4K.
- **High-RTT weak-network recovery**: Improved TailRTC congestion recovery, NACK/RTX pacing, and static-frame refinement on 150-240 ms links.

### Fixes
- **macOS Spaces & Mission Control shortcuts (#14)**: Preserved native CoreGraphics arrow and function key classification flags so `Ctrl+Arrow` switches Spaces and triggers Mission Control reliably from remote browsers.
- **Windows hybrid-GPU Remote Unlock Lock Screen (#16)**: Hardened secure desktop capture with cross-adapter DXGI output fallback and a safe secure-desktop fallback path on hybrid-GPU laptops running in SYSTEM service mode.

## v1.2.0 (2026-12-10)

### Highlights
- **Razor-sharp 1440p60 / 4K60 text clarity & weak-network recovery**: Overhauled TailRTC pacing, congestion recovery, and post-scroll refinement across macOS and Windows. Cuts 1440p60 HEVC full p99 latency by 85% (17.2 ms vs. 113.0 ms), cuts 4K60 HEVC CPU usage by 50%, snaps dense text sharp within half a second of stopping, and keeps high-RTT / lossy links crisp and responsive.
- **Wake-on-LAN & Tailnet relay wake**: Wake sleeping machines on your LAN directly from the macOS/Windows panel, browser viewer, or `tailremote wake` CLI, automatically relaying magic packets through any online peer on the same network.
- **Self-contained Windows `TailOpus` (128 kbps) & `MiniQr`**: Replaced third-party `libopus` and `qrcodegen` with zero-dependency in-tree encoders for cleaner 128 kbps stereo audio and a leaner Windows host.
- **Folder drag-and-drop & instant clipboard transfer**: Drop full folders recursively with independent transfer jobs, live progress queue, and immediate remote clipboard upload.
- **Windows HDR-to-SDR tone-mapping**: Automatically captures Windows HDR desktops in FP16 and tone-maps to BT.709 SDR so colors stay accurate instead of washed out.
- **Chrome-first frameless Connect**: Clicking Connect on macOS or Windows now prioritizes Chrome (`--app` frameless window) for the best WebRTC hardware HEVC experience, falling back cleanly to Edge, Brave, or the system browser.

### Fixes
- **Non-US keyboards & dead keys**: Inject Windows Set-1 hardware scan codes and forward dead keys accurately across international layouts.
- **Windows reliability**: Skip background Tailscale peer discovery in LAN-only mode (#8), fix WGC `FrameArrivedHandler` COM marshaling (#10), accept Tailscale `/subproc` in non-elevated Serve checks (#11), and fix Win10 WGC stalls and cross-GPU readback.
- **Web & mobile viewer**: Click-to-expand top bar, 120s auto-reconnect across host reboots, iPad Safari pinch-zoom and Magic Keyboard cursor fixes, Android Chrome tab-switcher zoom preservation, English-only diagnostic telemetry, and hardened viewer state transitions.
- **macOS virtual displays & viewport scaling**: Retry virtual display activation cleanly and cap ScreenCaptureKit capture size to the viewer's physical display resolution.
- **Release integrity**: Added SLSA build-provenance attestations and pinned all release workflow actions to immutable commit SHAs.

## v1.1.0 (2026-12-08)

### Highlights
- **Both installers under 500 KB**: Offloaded DTLS/SRTP crypto to native OS libraries (`CommonCrypto`/`Security.framework` on macOS, Windows CNG on Windows), trimmed DTLS client code and unused dependencies, bringing both signed installers below 500 KB (macOS notarized `.dmg` 474 KB, Windows EV-signed `setup.exe` 484 KB, `TailRemote.exe` under 1 MB).
- **10-byte binary input protocol**: Replaced JSON on the high-frequency mouse, wheel, and keyboard DataChannel hot path with fixed-size binary frames (-92% payload size).
- **Streamlined zero-JSON CLI**: Removed `--json`, `devices`, and `open` (run `tailremote` with no arguments to open the window). `tailremote status` now expands version, displays, active sessions, and Tailnet peers in one plain-text view, and `tailremote update` upgrades in place.

### Fixes
- **Android Chrome + Retina macOS**: Probe and upgrade HEVC `level-id` so Android Chrome no longer clamps Retina Mac capture down to 922x598.
- **Windows audio**: Auto-reopen WASAPI loopback on `AUDCLNT_E_DEVICE_INVALIDATED` (display wake / resolution switch) and keep web Sound button state in sync.
- **macOS**: Fixed background Tailscale peer refresh flicker in LAN-only Direct Network mode (#8).
- **Windows**: Fixed physical display adapter resolution via CCD on hybrid-GPU laptops (#7).
- **Windows**: Direct-launch the user's default browser via `AssocQueryStringW(ASSOCF_IS_PROTOCOL)` to avoid the Windows 11 "Select an app to open this 'https' link" prompt with Firefox and other non-Chromium browsers.
- **macOS & Windows**: Added a brief grace window on wake / network switch so transient Tailscale blips do not flash disconnect errors.
- **Web**: Stripped dangling `<link rel="modulepreload">` tags from release bundles (eliminating console 404s on load).

## v1.0.2 (2026-12-07)

### Highlights
- **Instant sharp Frame 0 & overhauled congestion control**: 12 Mbps LAN startup with crisp idle keyframes on macOS, 72% lower P95 queue delay, and eliminated 4K semi-idle bitrate starvation.
- **Native image & rich HTML clipboard**: Preserved images and rich HTML across macOS, Windows, and web viewer paste without breaking remote clipboard ownership.
- **One-click "Copy for AI" troubleshooting**: Concise plain-language error cards across macOS, Windows, and web with a sanitized diagnostic bundle referencing `SKILL.md`.

### Fixes
- **macOS & Web**: Fixed >4K Retina codec negotiation so high-DPI displays no longer fall back to 720p.
- **Windows**: Fixed Tailscale Serve 403 errors for non-admin users via Win32 SCM status checks and `net.selfIps`.
- **Windows**: Restored the fullscreen button in Chromium `--app=` standalone windows and replaced raster badges with crisp Direct2D vectors.
- **macOS**: Handled stale `/usr/local/bin/tailscale` wrapper scripts cleanly.

## v1.0.1 (2026-12-07)

### Highlights
- **Lower end-to-end latency**: Decoupled A/V sync, 1 ms Windows capture/pacing, and split hover mouse movement onto an unreliable unordered DataChannel (`PR-SCTP`) to eliminate head-of-line blocking on lossy Wi-Fi.
- **Smarter large-file transfer pacing**: Dynamically throttles HTTP file uploads (`HTTPTransferPacer`) when TailRTC GCC detects congestion during an active desktop session, restoring full speed once clear.
- **Native image & file paste**: Browser `paste` event now handles images (including TIFF) and Finder/Explorer file paste cleanly.

### Fixes
- **Web**: Instant sharp recovery when returning to a backgrounded browser tab or macOS fullscreen Space.
- **macOS**: Fixed bottom-bar updater layout bounce and refreshed `latest.json` before retrying failed updates.

## v1.0.0 (2026-12-06)

### Highlights
- **Custom pure-C WebRTC engine (`TailRTC`)**: Hardware-accelerated HEVC/H.264 video (`VideoToolbox`, NVENC, AMF, QuickSync), Opus audio, congestion control, and data channels with zero `libwebrtc` dependency.
- **Zero-framework native hosts**: Pure AppKit + `Network.framework` (`TailHTTP`) on macOS (signed & notarized `.dmg`), and pure Win32/Direct2D + Winsock2 (`TailHTTP`) on Windows (GlobalSign EV-signed installer).
- **In-session hot display switching & virtual displays**: Native HiDPI virtual displays on headless Macs, 1-click signed virtual display driver on Windows, and seamless display switching without reconnecting.
- **Desktop & touch viewer**: Frameless desktop app window, GPU local cursor and touch dock on phones/tablets, 3-zone drag-and-drop file transfer, and optional Lock Screen / UAC unlock helper.
- **CLI & AI agent ready**: `tailremote` CLI and `SKILL.md`.
