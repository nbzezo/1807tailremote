#include "LanApproval.h"
#include <cstdio>
#include <cstdlib>
using namespace tv::lan;
static void check(bool ok, const char* text) { if (!ok) { std::fprintf(stderr, "%s\n", text); std::exit(1); } }
static ConnectionRequest request(std::string id = "one") {
    ConnectionRequest out; out.id = id; out.peer = "192.168.1.2"; out.name = "A";
    out.installationId = std::string(32, 'a'); out.nonce = std::string(32, 'b'); return out;
}
int main() {
    ApprovalQueue queue; auto a = request(); ConnectionRequest out;
    bool sharing = false;
    auto enable = [&] { sharing = true; return true; };
    auto random = [] { return std::string("credential"); };
    check(queue.start(a, 100), "start request");
    check(!queue.start(request("duplicate"), 101), "one pending request per source");
    check(!queue.decide(a.id, true, false, 102, enable, random) && !sharing, "locked screen cannot approve");
    check(queue.cancel(a.id, a.peer, a.nonce, 103), "initiator cancel");
    check(!queue.decide(a.id, true, true, 104, enable, random) && !sharing, "late approval cannot enable sharing");
    a = request("two"); check(queue.start(a, 200), "restart after cancellation");
    check(!queue.decide(a.id, true, true, 30200, enable, random), "timeout rejects late approval");
    check(queue.poll(a.id, a.peer, a.nonce, 30201, out) && out.state == RequestState::Expired, "timeout state");
    a = request("three"); check(queue.start(a, 30300), "next request");
    check(!queue.decide(a.id, true, true, 30301, [] { return false; }, random), "sharing failure rejects approval");
    check(queue.poll(a.id, a.peer, a.nonce, 30302, out) && out.credential.empty(), "sharing failure saves no credential");
    a = request("four"); check(queue.start(a, 30400), "successful request");
    check(queue.decide(a.id, true, true, 30401, enable, random) && sharing, "approval enables global sharing");
    check(!queue.poll(a.id, "different peer", a.nonce, 30402, out), "another peer cannot retrieve grant");
    queue.setPaused(true);
    check(queue.poll(a.id, a.peer, a.nonce, 30403, out) && out.credential.empty(), "pause revokes active grants");
    check(!queue.start(request("five"), 30500), "pause refuses requests");
    queue.setPaused(false); queue.block(a.installationId);
    check(!queue.start(request("six"), 30600), "blocked identity refused");
    queue.unblock(a.installationId);
    check(queue.start(request("seven"), 100000), "unblock permits new request");
    queue.setReceiving(false);
    check(queue.pending(100001).empty(), "stop receiving cancels pending");
    std::puts("LAN approval state tests passed");
}
