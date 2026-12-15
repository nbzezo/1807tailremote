#include "Tailnet.h"
#include <cstdio>
#include <cstdlib>

namespace {
std::string config;
std::vector<std::wstring> commands;
bool failSetup = false;
void check(bool ok, const char* message) {
    if (!ok) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
}
bool fakeTailscale(std::wstring args, std::string& out, std::string& err, tv::TailnetErrKind* kind) {
    commands.push_back(args);
    if (args == L"serve status --json") { out = config; return true; }
    if (failSetup) {
        err = "Tailscale command failed";
        if (kind) *kind = tv::TailnetErrKind::Transient;
        return false;
    }
    return true;
}
tv::Tailnet host() {
    commands.clear();
    tv::Tailnet net;
    net.authority = "host.example.ts.net:7443";
    net.certDomains.push_back("host.example.ts.net");
    return net;
}
}

int main() {
    std::string err;
    tv::TailnetErrKind kind;
    config = R"({"TCP":{"7443":{"TCPForward":"localhost:3000"}}})";
    auto net = host();
    check(tv::configureServe(net, err, &kind, fakeTailscale), "setup falls back on conflict");
    check(net.authority == "host.example.ts.net:8443", "publish fallback URL");
    check(commands.size() == 2 && commands.back() == L"serve --bg --https=8443 http://127.0.0.1:17581", "configure only unused port");

    config = R"({"TCP":{"8443":{"HTTPS":true}},"Web":{"host.example.ts.net:8443":{"Handlers":{"/":{"Proxy":"http://127.0.0.1:17581"}}}}})";
    net = host();
    check(tv::configureServe(net, err, &kind, fakeTailscale), "reuse existing fallback");
    check(net.authority == "host.example.ts.net:8443" && commands.size() == 1, "restart does not reconfigure services");

    config = R"({"TCP":{"7443":{},"8443":{},"9443":{},"10443":{}}})";
    net = host();
    check(!tv::configureServe(net, err, &kind, fakeTailscale), "all occupied returns error");
    check(kind == tv::TailnetErrKind::Fatal && commands.size() == 1, "all occupied leaves config unchanged");

    config = "invalid JSON";
    net = host();
    check(!tv::configureServe(net, err, &kind, fakeTailscale) && commands.size() == 1, "invalid status cannot mutate config");

    config = "{}";
    net = host();
    net.certDomains.clear();
    check(!tv::configureServe(net, err, &kind, fakeTailscale) && commands.size() == 1, "missing certificates fail before setup");

    net = host();
    failSetup = true;
    check(!tv::configureServe(net, err, &kind, fakeTailscale), "CLI failure is surfaced");
    check(kind == tv::TailnetErrKind::Transient && net.authority == "host.example.ts.net:7443", "failed setup never publishes fallback URL");
    std::puts("serve setup tests passed");
}
