#include "SmallContainers.h"
#include "Tailnet.h"
#include "LanDiscovery.h"
#include "LanCredentials.h"
#include "ServePorts.h"
#include <windows.h>
#include <winhttp.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <mutex>
#include <optional>
#include <thread>
namespace tv {
namespace {
struct Internet { HINTERNET value; ~Internet(){if(value) WinHttpCloseHandle(value);} };
HINTERNET sharedSession() {
    static HINTERNET session = [] {
        HINTERNET h = WinHttpOpen(L"TailRemote", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
        if (h) WinHttpSetTimeouts(h, 1500, 1500, 2000, 2000);
        return h;
    }();
    return session;
}
bool validDns(const std::string& dns) {
    return !dns.empty() &&
           dns.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") == std::string::npos;
}
JsonDoc requestOnConnection(HINTERNET connect, const std::wstring& host, const wchar_t* path, bool post, int port) {
    Internet query{WinHttpOpenRequest(connect, post ? L"POST" : L"GET", path, nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE)};
    if (!query.value) return {};
    DWORD disable = WINHTTP_DISABLE_REDIRECTS;
    WinHttpSetOption(query.value, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable));
    auto origin = L"Origin: https://" + host + L":" + std::to_wstring(port);
    if (!WinHttpSendRequest(query.value, post ? origin.c_str() : nullptr, post ? DWORD(-1) : 0, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(query.value, nullptr)) return {};
    DWORD status = 0, length = sizeof(status);
    if (!WinHttpQueryHeaders(query.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &length, nullptr) || status != 200) return {};
    std::string body;
    char buffer[2048]; DWORD n;
    while (WinHttpReadData(query.value, buffer, sizeof(buffer), &n) && n) {
        body.append(buffer, n);
        if (body.size() > 32768) return {};
    }
    return JsonDoc::parse(body);
}
JsonDoc request(const std::string& dns, const wchar_t* path, bool post) {
    if (!validDns(dns)) return {};
    HINTERNET session = sharedSession();
    if (!session) return {};
    std::wstring name(dns.begin(), dns.end());
    for (int port : kServePorts) {
        Internet connect{WinHttpConnect(session, name.c_str(), INTERNET_PORT(port), 0)};
        if (!connect.value) continue;
        // Check identity before sending control requests to a fallback port.
        auto device = requestOnConnection(connect.value, name, L"/api/device", false, port);
        if (!device.isObject() || device.root().str("service") != "tailremote") continue;
        return requestOnConnection(connect.value, name, path, post, port);
    }
    return {};
}
bool isDesktopOs(const std::string& os) {
    std::string low;
    low.reserve(os.size());
    for (unsigned char c : os) low.push_back(static_cast<char>(std::tolower(c)));
    return low == "macos" || low == "windows" || low == "linux";
}
void sortPeersByName(std::vector<TailnetPeer>& list) {
    auto lessIgnoreCase = [](const std::string& a, const std::string& b) {
        const size_t n = std::min(a.size(), b.size());
        for (size_t i = 0; i < n; ++i) {
            unsigned char ca = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
            unsigned char cb = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
            if (ca != cb) return ca < cb;
        }
        return a.size() < b.size();
    };
    insertionSort(list.begin(), list.end(), [&](const TailnetPeer& a, const TailnetPeer& b) {
        if (a.available != b.available) return a.available;
        if (lessIgnoreCase(a.name, b.name)) return true;
        if (lessIgnoreCase(b.name, a.name)) return false;
        return a.dns < b.dns;
    });
}
}
std::vector<TailnetPeer> availableDesktops(
    const std::vector<TailnetPeer>& peers,
    std::function<void(const std::vector<TailnetPeer>&)> onPartial) {
    std::vector<TailnetPeer> desktopPeers;
    desktopPeers.reserve(peers.size());
    for (const auto& p : peers) {
        if (p.online && isDesktopOs(p.os) && validDns(p.dns)) {
            desktopPeers.push_back(p);
        }
    }

    const bool streaming = static_cast<bool>(onPartial);
    auto probePeer = [streaming](const TailnetPeer& peer) -> std::optional<TailnetPeer> {
        HINTERNET session = sharedSession();
        if (!session) return std::nullopt;
        std::wstring name(peer.dns.begin(), peer.dns.end());
        for (int port : kServePorts) {
            Internet connect{WinHttpConnect(session, name.c_str(), INTERNET_PORT(port), 0)};
            if (!connect.value) continue;
            const auto started = std::chrono::steady_clock::now();
            auto response = requestOnConnection(connect.value, name, L"/api/device", false, port);
            if (response.isObject() && response.root().str("service") == "tailremote") {
                double elapsedMs = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - started).count();
                bool viewing = response.root().boolean("viewing", false);
                // On background refreshes, take a warm 1-RTT sample if the first probe paid cold TCP + TLS cost.
                if (elapsedMs > 100.0 && !streaming) {
                    const auto warmStarted = std::chrono::steady_clock::now();
                    auto warm = requestOnConnection(connect.value, name, L"/api/device", false, port);
                    if (warm.isObject() && warm.root().str("service") == "tailremote") {
                        elapsedMs = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - warmStarted).count();
                        viewing = warm.root().boolean("viewing", viewing);
                    }
                }
                TailnetPeer out;
                out.id = peer.id.empty() ? peer.dns : peer.id;
                out.name = response.root().str("name", peer.dns);
                out.dns = peer.dns;
                out.os = peer.os;
                out.url = "https://" + serveAuthority(peer.dns, port);
                out.tailscaleUrl = out.url;
                out.installationId = response.root().str("installationId");
                out.sharing = response.root().boolean("sharing", true);
                out.acceptsRequests = response.root().boolean("acceptsRequests", false);
                out.deviceType = response.root().str("deviceType", "laptop") == "desktop" ? "desktop" : "laptop";
                out.available = true;
                out.viewing = viewing;
                out.latencyMs = std::max(1, static_cast<int>(std::lround(elapsedMs)));
                out.networkPath = peer.activeNetworkPath();
                response.root()["lan"].forEachArray([&](JsonVal item) {
                    if (!item.isObject()) return;
                    auto mac = wol::normalizeMac(item.str("mac"));
                    std::string ip = item.str("ip");
                    std::string bcast = item.str("broadcast");
                    std::string sub = item.str("subnet");
                    uint32_t dummy = 0;
                    if (!mac || !wol::parseIPv4(ip, dummy) || !wol::isValidBroadcastIPv4(bcast)) return;
                    out.lan.push_back(LanInterface{"", *mac, std::move(ip), std::move(bcast), std::move(sub)});
                });
                return out;
            }
        }
        return std::nullopt;
    };

    std::vector<TailnetPeer> found;
    std::mutex foundMutex;
    constexpr size_t kBatch = 16;
    for (size_t base = 0; base < desktopPeers.size(); base += kBatch) {
        const size_t count = std::min(kBatch, desktopPeers.size() - base);
        std::vector<std::thread> workers;
        workers.reserve(count);
        struct JoinGuard {
            std::vector<std::thread>& threads;
            ~JoinGuard() {
                for (auto& w : threads) {
                    if (w.joinable()) w.join();
                }
            }
        } joinGuard{workers};
        for (size_t i = 0; i < count; ++i) {
            const TailnetPeer& peer = desktopPeers[base + i];
            workers.emplace_back([&probePeer, &found, &foundMutex, &onPartial, peer]() {
                if (auto item = probePeer(peer)) {
                    std::vector<TailnetPeer> snapshot;
                    {
                        std::lock_guard lock(foundMutex);
                        found.push_back(std::move(*item));
                        sortPeersByName(found);
                        if (onPartial) snapshot = found;
                    }
                    if (onPartial && !snapshot.empty()) {
                        onPartial(snapshot);
                    }
                }
            });
        }
        for (auto& w : workers) {
            if (w.joinable()) w.join();
        }
    }
    // Re-read Tailscale status once after probing so Active/CurAddr/Relay reflect the fresh traffic.
    if (!found.empty()) {
        auto latestRes = readTailnet();
        if (latestRes.ok()) {
            FlatMap<std::string, std::string> pathById, pathByDns;
            for (const auto& node : latestRes.net.peers) {
                auto path = node.activeNetworkPath();
                if (path.empty()) continue;
                if (!node.id.empty()) pathById[node.id] = path;
                if (!node.dns.empty()) pathByDns[node.dns] = path;
            }
            for (auto& p : found) {
                if (auto it = pathById.find(p.id); it != pathById.end()) {
                    p.networkPath = it->second;
                } else if (auto it2 = pathByDns.find(p.dns); it2 != pathByDns.end()) {
                    p.networkPath = it2->second;
                }
            }
        }
        wol::cacheOnlinePeers(found);
    }

    // Merge offline desktop peers that have a cached WoL MAC so the UI can wake them.
    for (const auto& candidate : lan::discoverCandidates()) {
        HINTERNET session = sharedSession();
        if (!session) break;
        std::wstring host(candidate.host.begin(), candidate.host.end());
        Internet connection{WinHttpConnect(session, host.c_str(), candidate.port, 0)};
        if (!connection.value) continue;
        Internet query{WinHttpOpenRequest(connection.value, L"GET", L"/api/lan/device", nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE)};
        if (!query.value) continue;
        DWORD flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID;
        DWORD disable = WINHTTP_DISABLE_REDIRECTS;
        if (!WinHttpSetOption(query.value, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags)) ||
            !WinHttpSetOption(query.value, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable))) continue;
        const auto started = std::chrono::steady_clock::now();
        // Discovery sends no secrets. Approval must independently compare the TLS
        // fingerprint on both endpoints before any grant can be released.
        if (!WinHttpSendRequest(query.value, nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(query.value, nullptr)) continue;
        DWORD status = 0, size = sizeof(status);
        if (!WinHttpQueryHeaders(query.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            nullptr, &status, &size, nullptr) || status != 200) continue;
        std::string body; char bytes[2048]; DWORD count = 0;
        bool readOk = true;
        for (;;) {
            if (!WinHttpReadData(query.value, bytes, sizeof(bytes), &count)) { readOk = false; break; }
            if (!count) break;
            body.append(bytes, count);
            if (body.size() > 8192) { readOk = false; break; }
        }
        if (!readOk) continue;
        auto response = JsonDoc::parse(body); auto device = response.root();
        if (!response.isObject() || device.str("service") != "tailremote" || device.i32("version") != lan::kProtocolVersion ||
            device.str("installationId") != candidate.installationId) continue;
        TailnetPeer peer;
        peer.installationId = candidate.installationId; peer.id = "lan:" + candidate.installationId;
        peer.name = device.str("name", candidate.host); peer.dns = candidate.host; peer.os = "windows";
        peer.lanUrl = "https://" + candidate.host + ":" + std::to_string(candidate.port);
        peer.url = peer.lanUrl; peer.networkPath = "lan";
        peer.deviceType = device.str("deviceType", "laptop");
        peer.sharing = device.boolean("sharing"); peer.acceptsRequests = device.boolean("acceptsRequests");
        PCCERT_CONTEXT certificate = nullptr; size = sizeof(certificate);
        if (WinHttpQueryOption(query.value, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &certificate, &size)) {
            BYTE hash[32]; DWORD hashSize = sizeof(hash);
            if (CryptHashCertificate2(BCRYPT_SHA256_ALGORITHM, 0, nullptr, certificate->pbCertEncoded, certificate->cbCertEncoded, hash, &hashSize)) {
                std::string fingerprint; constexpr char hex[] = "0123456789abcdef";
                for (BYTE b : hash) { fingerprint += hex[b >> 4]; fingerprint += hex[b & 15]; }
                lan::CredentialVault vault;
                for (const auto& permission : vault.list()) if (permission.outgoing && permission.installationId == peer.installationId && permission.fingerprint == fingerprint) peer.trusted = true;
            }
            CertFreeCertificateContext(certificate);
        }
        peer.latencyMs = std::max(1, static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started).count()));
        lan::mergeVerifiedPeer(found, std::move(peer));
    }
    auto cached = wol::loadCachedPeers();
    if (!cached.empty()) {
        std::vector<std::string> onlineKeys;
        onlineKeys.reserve(found.size() * 2);
        for (const auto& p : found) {
            if (!p.id.empty()) onlineKeys.push_back(p.id);
            if (!p.dns.empty()) onlineKeys.push_back(p.dns);
            if (!p.installationId.empty()) onlineKeys.push_back(p.installationId);
        }
        for (const auto& c : cached) {
            if (c.lan.empty()) continue;
            if ((!c.id.empty() && containsValue(onlineKeys, c.id)) ||
                (!c.dns.empty() && containsValue(onlineKeys, c.dns)) ||
                (!c.installationId.empty() && containsValue(onlineKeys, c.installationId))) {
                continue;
            }
            TailnetPeer offline;
            offline.id = c.id.empty() ? c.dns : c.id;
            offline.installationId = c.installationId;
            offline.name = c.name.empty() ? c.dns : c.name;
            offline.dns = c.dns;
            offline.url = c.dns.empty() ? std::string() : ("https://" + c.dns + ":7443");
            offline.deviceType = c.deviceType.empty() ? "laptop" : c.deviceType;
            offline.online = false;
            offline.available = false;
            offline.lan = c.lan;
            for (const auto& p : peers) {
                if ((!c.id.empty() && p.id == c.id) || (!c.dns.empty() && p.dns == c.dns)) {
                    offline.lastSeen = p.lastSeen;
                    break;
                }
            }
            found.push_back(std::move(offline));
        }
    }
    sortPeersByName(found);
    return found;
}
bool reverseActive(const std::string& dns,bool switchDirection) {
    auto result=request(dns,L"/api/control-state",switchDirection);
    return result.isObject() && result.root().boolean("viewing",false);
}
}
