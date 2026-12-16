# Technical debt

Items from the December 2026 review. The Windows host and the shared web viewer were fixed first
(see `CHANGELOG.md`, Unreleased). What follows is the work still open, by platform, with the
Windows change to mirror where one exists. None of these items changes runtime performance.

## LAN discovery — before commercial release

Track these three deferred items against the [Windows implementation plan](LAN-HANDOFF.md). All three must be verified before commercial distribution.

| ID | Deferred work | Acceptance |
| --- | --- | --- |
| LAN-01 | Replace per-device credentials with cryptographic key pairing. | Verify both endpoints, support revocation and key rotation, require fresh approval after identity loss. A copied name or discovery ID grants no access. |
| LAN-02 | Restrict approval to the approved session. | With sharing off on B, approving A leaves global sharing off and C cannot join. Ending A removes the grant. Remembered permission can authorize a new separate session. |
| LAN-03 | Default LAN discovery off, including on public networks. | Fresh installs send no discovery queries or advertisements until enabled. Test network profile changes and preserve explicit user choices on upgrade. |

## macOS host

| # | Item | Where | Windows reference |
| :-- | :-- | :-- | :-- |
| M1 | Update source now uses this fork's GitHub Releases and supports a build-time override. Remaining: an ad-hoc-signed build (no Team ID) accepts any validly signed app; tighten publisher verification. | `macos/Sources/TailRemote/Updater.swift:105` | `windows/host/Updater.h` (`kManifestUrl`, `updatesEnabled()`), `windows/CMakeLists.txt` |
| M2 | No `Content-Security-Policy` on `index.html`. Add the same policy with a per-response script nonce on every `<script>` tag. | `macos/Sources/TailRemote/Server.swift` (index route) | `windows/host/HostRoutes.cpp` (`addScriptNonce`, `indexContentSecurityPolicy`) |
| M3 | Direct Network cookie uses `SameSite=Lax`; Windows and Linux use `Strict`. | `Server.swift:420` | `windows/host/Host.cpp` (`makeDirectCookie`) |
| M4 | Direct token re-checked with `==` instead of `DirectNetworkConfig.constantTimeEqual`. Already behind the cookie check, so low risk; fix for consistency. | `macos/Sources/TailRemote/HostController.swift:272` | — |
| M5 | Native UI has no Vietnamese. Add `vi` to the language enum, string tables and system-language detection. | `AppLanguage.swift:40`, `AppLanguageStrings.swift` | `windows/host/I18n.cpp` (`kVi`) |
| M6 | Swift unit tests (`macos/Tests`) do not run in CI. Add a `macos-latest` job running `swift test`. | `.github/workflows/` | — |
| M8 | Auto-fit resolution only runs for Windows hosts. macOS virtual displays already match the device screen on selection; extend `web/auto-fit.js` to macOS physical displays (`displayModeControls`, modes in `display.modes` with a HiDPI flag). | `web/auto-fit.js` (`fitDisplayToViewer`), `web/display-mode.js` | `web/app.js` (`selectDisplay`, `refitToViewer`) |
| M7 | Check whether failed-auth tracking is bounded per source address. | `Server.swift` | `windows/host/Host.cpp` (`authFailuresFor`) |

## Linux / Omarchy host

| # | Item | Where | Windows reference |
| :-- | :-- | :-- | :-- |
| L1 | No `Content-Security-Policy` on `index.html`. | `linux/src/tr_host.c` (`handle_index_html`) | `windows/host/HostRoutes.cpp` |
| L2 | When the failed-auth table is full, slot 0 is overwritten. An address flood can evict a locked-out entry; evict expired, then least-recent, entries instead. | `linux/src/tr_host.c` (`auth_record_failure`) | `windows/host/Host.cpp` (`authFailuresFor`) |
| L3 | Direct cookie has no `Secure` flag when TLS is enabled. | `tr_host.c` (bootstrap `Set-Cookie`) | `makeDirectCookie(token, secure)` in `windows/host/Host.cpp` takes the flag (Windows Direct Network is HTTP-only today) |
| L4 | Wayland panel has no Vietnamese. | `linux/src/tr_panel_wayland.c` | `windows/host/I18n.cpp` |
| L5 | `tailremote-host.service` only sets `NoNewPrivileges`. Evaluate `ProtectSystem=strict`, `ProtectHome=read-only` with `ReadWritePaths=` for config and transfer folders, `PrivateTmp`, `RestrictAddressFamilies`. It needs the Wayland and PipeWire sockets, so test on Hyprland. | `linux/packaging/tailremote-host.service` | — |
| L7 | Auto-fit resolution is not enabled for Linux hosts; Hyprland headless outputs accept arbitrary sizes, so the viewer window size could be used directly. | `web/auto-fit.js` | `web/app.js` (`refitToViewer`) |
| L6 | No update channel exists yet; if one is added, follow the Windows build-time URL design from the start. | — | `windows/host/Updater.h` |

## Windows: deferred

| # | Item | Why deferred |
| :-- | :-- | :-- |
| W1 | Sign `latest.json` (for example ECDSA P-256, which CNG verifies natively) and verify the signature in the updater, so manifest integrity does not rest on TLS alone. Unsigned builds currently accept unsigned update packages (`UpdaterApply.cpp`, `requireSignature`). | Needs a signing key kept outside the repository and a signing step in `release.yml`. Only matters once you publish your own manifest. |
| W2 | `/CETCOMPAT` (hardware shadow stack) on `TailRemote.exe`. | A link flag with no runtime cost, but it must be tested on CET-capable hardware with GPU drivers loaded before shipping. |
| W3 | `tailremote.com` (CLI) and `TailRemote.Setup.exe` are built with `/GS-`. | Intentional: both link with `/NODEFAULTLIB` and a custom entry point, and `/GS` needs the CRT to set up the stack cookie. Both are small launchers with fixed-size buffers. Revisit only if they start parsing untrusted input. |
| W4 | Pin `actions/github-script` in `close-prs.yml` to a commit SHA. | The SHA could not be looked up from this environment. Dependabot (`.github/dependabot.yml`) can open the pin PR. |

## Shared / documentation

| # | Item |
| :-- | :-- |
| D1 | Add `docs/i18n/README.vi.md` and link it from the README language bar. |
| D2 | README, `SECURITY.md`, issue templates, workflows and in-app links still point at `LewisOrton/tailremote` and `tailremote.com`. Decide which should point at this fork. |
| D3 | `web/viewer.webmanifest` only has an SVG icon and a 180 px PNG; Android installability prefers 192 px and 512 px PNGs. Each PNG adds to the bundled web size, so weigh that against the size budget. |
