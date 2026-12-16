#include "LanHost.h"
#include "LanClient.h"
#include <windows.h>
#include <winhttp.h>
#include <cstdio>
#include <cstdlib>
static void check(bool ok, const char* message) { if (!ok) { std::fprintf(stderr, "%s\n", message); std::exit(1); } }
static DWORD proxyStatus(const std::wstring& url) {
    URL_COMPONENTS parts{}; parts.dwStructSize = sizeof(parts); parts.dwHostNameLength = static_cast<DWORD>(-1);
    check(WinHttpCrackUrl(url.c_str(), 0, 0, &parts) != FALSE, "proxy URL");
    std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    auto session = WinHttpOpen(L"LAN flow test", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
    WinHttpSetTimeouts(session, 5000, 5000, 5000, 5000);
    auto connection = WinHttpConnect(session, host.c_str(), parts.nPort, 0);
    auto request = WinHttpOpenRequest(connection, L"GET", L"/probe", nullptr, nullptr, nullptr, 0);
    check(request && WinHttpSendRequest(request, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(request, nullptr), "browser-to-loopback proxy request");
    DWORD status = 0, size = sizeof(status);
    check(WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr) != FALSE, "proxy status");
    WinHttpCloseHandle(request); WinHttpCloseHandle(connection); WinHttpCloseHandle(session); return status;
}
int main() {
    std::atomic_bool sharing{false};
    tv::lan::Host host([&] { return sharing.load(); }, [&] { sharing = true; return true; }, [](tv::http::Server& server) {
        server.Get("/probe", [](const tv::http::Request& request, tv::http::Response& response) {
            response.status = request.lanGrantActive && request.lanGrantActive->load() && request.lanOwner.starts_with("lan:") ? 200 : 403;
            response.set_content("LAN viewer fixture", "text/plain");
        });
    }, std::string(32, 'b'));
    check(host.start(false, "127.0.0.1"), "start independent TLS LAN host without Tailscale or discovery side effects");
    tv::lan::Endpoint endpoint{"127.0.0.1", std::string(32, 'b'), host.port()};
    auto device = tv::lan::requestJson(endpoint, "/api/lan/device");
    check(device.status == 200 && !device.body.root().boolean("sharing") && device.fingerprint.size() == 64, "discover sharing-off host over TLS");
    auto request = tv::MutJsonDoc::object(); std::string nonce(32, 'a');
    request.root().set("name", "A").set("installationId", std::string(32, 'a')).set("nonce", nonce);
    auto start = tv::lan::requestJson(endpoint, "/api/lan/request", request.dump(), device.fingerprint);
    check(start.status == 202 && !sharing, "request cannot enable sharing");
    auto id = start.body.root().str("requestId"); auto pending = host.approvals().pending(GetTickCount64());
    check(pending.size() == 1 && pending[0].code == tv::lan::comparisonCode(device.fingerprint, nonce, id), "comparison code agrees at both endpoints");
    auto poll = tv::MutJsonDoc::object(); poll.root().set("requestId", id).set("nonce", nonce);
    auto state = tv::lan::requestJson(endpoint, "/api/lan/poll", poll.dump(), device.fingerprint);
    check(state.body.root().str("state") == "pending" && state.body.root().str("credential").empty(), "pending has no credential");
    check(host.approvals().decide(id, true, true, GetTickCount64(), [&] { sharing = true; return true; }, [] { return std::string(64, 'c'); }), "local approval");
    state = tv::lan::requestJson(endpoint, "/api/lan/poll", poll.dump(), device.fingerprint);
    auto credential = state.body.root().str("credential");
    check(state.body.root().str("state") == "accepted" && !credential.empty() && sharing, "approved peer gets its own credential over pinned TLS");
    tv::http::Request fallback;
    fallback.path = "/probe"; fallback.method = "GET"; fallback.remote_addr = "100.64.0.2";
    fallback.headers["x-tailremote-lan-grant"] = credential;
    check(host.authorizeFallback(fallback) && fallback.lanGrantActive->load(), "authenticated fallback preserves grant across transport addresses");
    tv::lan::ViewerProxy proxy(endpoint, device.fingerprint, credential);
    check(proxy.start() && proxyStatus(proxy.url()) == 200, "approved browser proxy reaches authenticated viewer route");
    tv::lan::ViewerProxy stranger(endpoint, device.fingerprint, "wrong credential");
    check(stranger.start() && proxyStatus(stranger.url()) == 401, "third peer has no access");
    tv::lan::ViewerProxy impostor(endpoint, std::string(64, '0'), credential);
    check(impostor.start() && proxyStatus(impostor.url()) == 502, "identity mismatch stops proxy before credentials");
    host.approvals().setPaused(true);
    check(!host.authorizeFallback(fallback), "pause denies the Tailscale fallback grant too");
    check(proxyStatus(proxy.url()) == 401, "pause invalidates issued grant immediately");
    host.stop();
    std::puts("LAN TLS approval and viewer proxy integration passed");
}
