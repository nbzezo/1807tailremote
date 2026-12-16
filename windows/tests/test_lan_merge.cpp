#include "LanDiscovery.h"
#include <cstdio>
#include <cstdlib>
static void check(bool ok, const char* text) {
    if (!ok) { std::fprintf(stderr, "%s\n", text); std::exit(1); }
}
int main() {
    std::vector<tv::TailnetPeer> peers;
    tv::TailnetPeer a; a.name = "same name"; a.installationId = "a"; a.tailscaleUrl = "https://a:7443";
    tv::lan::mergeVerifiedPeer(peers, a);
    tv::TailnetPeer lan = a; lan.tailscaleUrl.clear(); lan.lanUrl = "http://192.168.1.2:7445";
    tv::lan::mergeVerifiedPeer(peers, lan);
    check(peers.size() == 1, "same installation merges");
    check(!peers[0].lanUrl.empty() && !peers[0].tailscaleUrl.empty(), "both routes retained");
    tv::TailnetPeer b = a; b.installationId = "b";
    tv::lan::mergeVerifiedPeer(peers, b);
    check(peers.size() == 2, "same name never merges distinct installations");
    b.installationId.clear();
    tv::lan::mergeVerifiedPeer(peers, b);
    tv::lan::mergeVerifiedPeer(peers, b);
    check(peers.size() == 4, "legacy peers without identity remain separate");
    check(!peers[0].acceptsRequests, "merging metadata does not grant authorization");
    std::puts("LAN merge tests passed");
}
