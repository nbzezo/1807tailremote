#pragma once
#include "Tailnet.h"
#include <cstdint>
#include <memory>

namespace tv::lan {
inline constexpr wchar_t kService[] = L"_tailremote._tcp.local";
inline constexpr int kProtocolVersion = 1;
// An installation identifier is a display/deduplication hint, never a credential.
std::string installationId();
bool discoveryEnabled();
bool setDiscoveryEnabled(bool enabled, std::string* error = nullptr);
struct Candidate {
    std::string host, installationId;
    uint16_t port = 0;
};
// Fresh multicast queries only; results are untrusted until the service is probed.
std::vector<Candidate> discoverCandidates();
class Advertisement {
public:
    explicit Advertisement(uint16_t port);
    ~Advertisement();
    Advertisement(const Advertisement&) = delete;
    bool registered() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};

inline void mergeVerifiedPeer(std::vector<TailnetPeer>& peers, TailnetPeer incoming) {
    if (!incoming.installationId.empty()) {
        for (auto& existing : peers) {
            if (existing.installationId != incoming.installationId) continue;
            // Retain both routes. Discovery IDs do not authorize either route.
            if (!incoming.lanUrl.empty()) {
                existing.lanUrl = incoming.lanUrl; existing.networkPath = "lan";
                existing.sharing = incoming.sharing; existing.acceptsRequests = incoming.acceptsRequests;
                existing.latencyMs = incoming.latencyMs;
            }
            existing.trusted = existing.trusted || incoming.trusted;
            if (!incoming.tailscaleUrl.empty()) existing.tailscaleUrl = incoming.tailscaleUrl;
            existing.available = existing.available || incoming.available;
            return;
        }
    }
    peers.push_back(std::move(incoming));
}
}
