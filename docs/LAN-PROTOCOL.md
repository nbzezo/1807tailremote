# Windows LAN protocol, version 1

This implements the internal-release policy in [LAN-HANDOFF.md](LAN-HANDOFF.md).
Commercial-release changes remain tracked by [LAN-01, LAN-02 and LAN-03](TECH_DEBT.md#lan-discovery--before-commercial-release).

## Discovery and transport

Windows DNS-SD registers `_tailremote._tcp.local`. The instance is a random,
persisted 128-bit installation ID. TXT contains only `version=1` and `id=<id>`;
SRV supplies the port. Names, IP addresses and discovery IDs grant no access.
MAC addresses, credentials and permission lists are never advertised.

Discovery is initially enabled on all network profiles for this internal build.
The explicit discovery setting persists. Disabling it stops queries and removes
the advertisement, while the independent listener still supports manual requests.
The receiver and pause settings are separate. Multicast results are freshly queried,
checked for supported version and self identity, then probed before presentation.
LAN and Tailscale rows merge by installation ID and preserve both route fields.

The dedicated LAN listener uses Schannel TLS 1.2. Its default TCP port is 7445,
with an available-port fallback. A configured Direct listener takes priority over
that default. The current LAN port appears in LAN settings. Incoming requests
must originate on an active IPv4 LAN subnet; Internet port forwarding, router
configuration and Tailscale configuration are not performed by this feature.

The server certificate uses a Windows-protected RSA private key and its public
certificate is persisted so its SHA-256 fingerprint survives a host restart.
A change of host account/key/certificate requires fresh approval. This TLS key
is a server transport identity; remembered device access uses separate random
credentials rather than device key pairing.

## Approval

The unauthenticated TLS endpoints are:

| Endpoint | Method | Purpose |
| --- | --- | --- |
| `/api/lan/device` | GET | Service/version, installation ID, display name/type, sharing and receiver state |
| `/api/lan/request` | POST | Submit installation ID, display name and a random 128-bit client nonce |
| `/api/lan/poll` | POST | Poll using request ID and client nonce on the initiating source |
| `/api/lan/cancel` | POST | Cancel the initiating request, including a grant not yet used for an offer |
| `/api/lan/resume` | POST | Present a remembered per-device secret over an already pinned TLS connection |

The requester first obtains the server certificate fingerprint, and pins it for
every following TLS connection before writing application bytes. Both computers
show the first 32 bits of:

`SHA256("TailRemote-LAN-1:" + fingerprint + ":" + clientNonce + ":" + requestId)`

The displayed eight hexadecimal characters are grouped as `ABCD-EF01`. Users
must compare the codes on both computers. An untrusted self-signed certificate
alone does not authenticate the peer.

Requests expire after 30 seconds. One request per source may be pending;
repeated requests and total tracked requests are bounded. Cancellation, expiry,
rejection and late approval cannot grant access. Local approval requires the
unlocked Default desktop. Stopping receipt cancels pending requests. Pausing
invalidates grants and disconnects sessions across the host's listeners.

Accepting enables the existing global Share This PC / Direct switch. The approval
dialog explains that sharing remains enabled after disconnection and that other
currently authorized computers can connect. A failed sharing enable creates no
remembered permission.

Remember is initially unchecked. When selected, the host generates a distinct
256-bit secret for that device and persists it using Windows DPAPI. The requester
stores that secret together with the pinned server fingerprint. Automatic
connection and permission to enable sharing are independent settings; the latter
is initially off. Revocation removes the persisted secret and invalidates active
grants. An invalid or corrupt DPAPI vault authorizes nobody.

## Viewer and administration

An approved request receives a separate temporary bearer credential through
pinned TLS. It authorizes the current native proxy connection, including media
renegotiation and display changes. Starting a new LAN connection through the panel
either resumes a remembered permission or asks again. Session-only approval is
the separate commercial-release change tracked by LAN-02.

The browser uses an independent HTTP listener bound exclusively to loopback on
the requesting computer. Its proxy validates local Host and mutation Origin,
pins the remote TLS certificate, and injects the temporary credential into an
Authorization header. The credential is absent from browser URLs, discovery and
logs. File responses and upload bodies stream through the proxy.

The remote request carries internal grant metadata that cannot be supplied by
an HTTP header. Viewer ownership is associated with that grant, rather than the
untrusted name or discovery ID. The existing administration routes remain local.
LAN status, approval, preference and permission-management APIs are registered
only on the existing loopback administration listener.

MAC/interface information is available only through the authenticated
`/api/lan-private/wake` route. Remembered LAN peers can cache it for Wake-on-LAN;
forgetting a permission removes matching installation data from that cache.

## Remaining validation

On 2026-12-16 the current Windows x64 Release build completed using
`windows/build.ps1 -Architecture x64 -Cache .build/release -UnitTests`.
CTest completed with 19/19 passing tests, including all five LAN tests.
The executable is at `.build/release/build-x64/Release/TailRemote.exe`.
These results cover the latest source including the Tailscale fallback changes,
but do not demonstrate a real Tailscale outage recovery or multicast reachability.

The automated integration fixture exercises the TLS approval and browser proxy
using loopback. It does not substitute for Windows A/B/C tests of multicast,
firewall profiles, desktop lock, GPU/WebRTC media, clipboard or file transfer.
When a new proxy request cannot establish the LAN transport, it can try the
Tailscale URL supplied by the approved device over its pinned TLS channel. The
fallback verifies the normal CA/hostname certificate, carries the same live LAN
grant, and remains subject to revocation and pause. It never uses an arbitrary
merged discovery route, retries after an identity mismatch or denial, or replays
a request whose application body has already been sent. Recovery of live media
after a physical network change still requires the two-computer checks.
