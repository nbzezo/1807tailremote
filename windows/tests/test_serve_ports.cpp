#include "ServePorts.h"
#include <cstdio>
#include <cstdlib>

static void check(bool ok, const char* message) {
    if (!ok) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
}

int main() {
    const std::string dns = "host.example.ts.net";
    auto empty = tv::JsonDoc::parse("{}");
    check(tv::freeServePort(empty.root(), dns, 7443), "fresh host uses default");
    auto other = tv::JsonDoc::parse(R"({"TCP":{"7443":{"HTTPS":true}},"Web":{"host.example.ts.net:7443":{"Handlers":{"/":{"Proxy":"http://127.0.0.1:3000"}}}}})");
    check(!tv::freeServePort(other.root(), dns, 7443), "preserve other HTTPS service");
    check(!tv::existingServePort(other.root(), dns), "other proxy is not TailRemote");
    check(tv::freeServePort(other.root(), dns, 8443), "fallback remains available");
    auto foreground = tv::JsonDoc::parse(R"({"Foreground":{"session":{"TCP":{"7443":{"HTTPS":true}}}}})");
    check(!tv::freeServePort(foreground.root(), dns, 7443), "preserve foreground Serve configuration");
    auto existing = tv::JsonDoc::parse(R"({"TCP":{"8443":{"HTTPS":true}},"Web":{"host.example.ts.net:8443":{"Handlers":{"/":{"Proxy":"http://127.0.0.1:17581"}}}}})");
    check(tv::existingServePort(existing.root(), dns) == 8443, "reuse fallback even when default is free");
    auto funnel = tv::JsonDoc::parse(R"({"TCP":{"8443":{"HTTPS":true}},"Web":{"host.example.ts.net:8443":{"Handlers":{"/":{"Proxy":"http://127.0.0.1:17581"}}}},"AllowFunnel":{"host.example.ts.net:8443":true}})");
    check(!tv::existingServePort(funnel.root(), dns), "never adopt public Funnel");
    check(!tv::freeServePort(funnel.root(), dns, 8443), "never overwrite public Funnel");
    auto mixed = tv::JsonDoc::parse(R"({"TCP":{"7443":{"HTTPS":true}},"Web":{"host.example.ts.net:7443":{"Handlers":{"/":{"Proxy":"http://127.0.0.1:17581"},"/other":{"Proxy":"http://127.0.0.1:3000"}}}}})");
    check(!tv::existingServePort(mixed.root(), dns), "do not adopt a shared service");
    auto tcp = tv::JsonDoc::parse(R"({"TCP":{"7443":{"TCPForward":"localhost:3000"},"8443":{},"9443":{},"10443":{}}})");
    for (int port : tv::kServePorts)
        check(!tv::freeServePort(tcp.root(), dns, port), "all occupied ports are preserved");
    check(tv::serveAuthority(dns, 8443) == dns + ":8443", "URL uses selected port");
    check(tv::peerServePort(dns, "https://" + dns + ":9443") == 9443, "relay uses discovered port");
    check(tv::peerServePort(dns, "https://other.example.ts.net:9443") == 0, "reject foreign relay URL");
    check(tv::peerServePort(dns, "https://" + dns + ":9443/path") == 0, "reject unexpected relay URL");
    check(tv::peerServePort(dns, "") == 7443, "legacy peers retain default port");
    std::puts("serve port tests passed");
}
