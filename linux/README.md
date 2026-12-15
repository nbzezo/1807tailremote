# Ubuntu GNOME host

The Ubuntu build uses XDG Desktop Portal RemoteDesktop + ScreenCast for GNOME
Wayland, rather than Hyprland's screencopy and virtual input protocols. This
backend is experimental: compilation and a mock portal contract are tested;
screen streaming on a physical GNOME desktop still needs end-to-end validation.

## Build and install

On Ubuntu 24.04 or newer, in the repository root:

```sh
sudo apt-get update
sudo apt-get install -y build-essential cmake ninja-build pkg-config \
  libwayland-dev wayland-protocols libpipewire-0.3-dev libglib2.0-dev \
  curl bzip2 dpkg-dev dbus-daemon
bash linux/build-ubuntu.sh
sudo apt-get install ./.build/ubuntu-gnome/tailremote_*.deb
```

The script builds minimal Mbed TLS with its pinned checksum, compiles with
`TAILREMOTE_USE_PORTAL=ON`, runs CTest, and creates a native-architecture `.deb`.
`TAILREMOTE_BUILD_DIR` and `TAILRTC_MBEDTLS_PREFIX` can override build locations;
extra arguments are passed to CMake, e.g. `-DTAILREMOTE_VERSION=2.0.2`.
The package declares shared-library, GNOME portal, and command dependencies.
Install the matching GPU encoder runtime (`libva2` plus the GPU's VA-API driver,
or NVIDIA's proprietary driver) if it is not already available.

Run as your normal desktop user from a terminal in the logged-in GNOME session:

```sh
tailremote up
# Or for LAN/VPN access without Tailscale:
tailremote up --direct --no-serve
```

GNOME asks you to choose a monitor and allow keyboard/pointer control. Approve
that dialog locally; cancellation or denial aborts startup. The host prints the
viewer URL after approval. `tailremote status` only queries diagnostics and never
opens a permission dialog. Tailscale mode requires Tailscale and HTTPS/Serve setup.
Keep Direct Network URLs private: they contain the access token.

For subsequent graphical logins, optionally enable the user service:

```sh
systemctl --user daemon-reload
systemctl --user enable --now tailremote-host.service
tailremote panel
```

Installation does not enable the service or change the firewall. The service is
bound to `graphical-session.target`; it stops when you log out. GNOME's approval
is still required when a new host process starts. Do not run the host with sudo
or enable user lingering as a replacement for a desktop session.

## Feature audit

| Feature | GNOME portal build |
| --- | --- |
| Screen capture | One locally selected monitor, mapped PipeWire RGB buffers |
| Mouse, wheel, keyboard | Portal input, shared DOM/evdev keymap, release held keys/buttons on disconnect |
| Revocation | Stops capture/input and reports screen/input unavailable; restart to reauthorize |
| Audio | Existing PipeWire system-audio capture |
| HEVC/H.264 | Existing NVENC/VA-API hardware encoders; no software fallback |
| File upload/download | Existing Downloads/Desktop destinations, including XDG user directories |
| Clipboard | Optional Clipboard portal; older portals return HTTP 501 instead of a false success |
| Awake while connected | GNOME idle inhibition plus existing systemd sleep inhibition |
| Hub, QR, Tailscale/LAN, Wake-on-LAN API | Existing Linux implementation |
| Virtual monitor, Match screen, changing host resolution | Unavailable; hidden in capability flags |
| Unattended login/unlock, headless, Xorg | Unavailable in this GNOME Wayland backend |
| Hyprland window-aware file drop | Unavailable on GNOME; use explicit Downloads/Desktop upload |
| Cursor and static desktop | Cursor is embedded; retained frames refresh a static screen while viewers connect |

The portal session lasts for the host process and is shared by its authorized
viewers. Permission restoration tokens are not stored. If sharing is stopped in
GNOME, restart the host and grant a new session. Clipboard access is negotiated
before starting, remains optional, and respects revocation.

For Arch/Hyprland, keep the default `TAILREMOTE_USE_PORTAL=OFF` build. The two
backends are selected at build time, not by changing a user's GNOME session.

## Verification and troubleshooting

```sh
ctest --test-dir .build/ubuntu-gnome --output-on-failure
tailremote status
journalctl --user -u tailremote-host.service -n 50 --no-pager
systemctl --user status xdg-desktop-portal xdg-desktop-portal-gnome pipewire
```

Portal contract tests run on a private D-Bus and cover approval, denial,
immediate responses, selected monitor validation, input coordinates/key release,
old portals without clipboard, clipboard Unix FD transfers and limits, and session revocation. They do not grant access
to or capture the test machine's desktop.

Before calling a release ready, test on Ubuntu GNOME with a real GPU: approve and
cancel sharing, stream to a browser, test modifiers/touch/wheel/audio/file transfer,
revoke sharing, and log out/in with the user service enabled.

API references: [RemoteDesktop](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.RemoteDesktop.html),
[ScreenCast](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.ScreenCast.html),
[Clipboard](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.Clipboard.html).
