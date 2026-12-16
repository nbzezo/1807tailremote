#pragma once
#include "TailHTTP.h"
#include "Json.h"
#include "LanTls.h"
#include <thread>
namespace tv::lan {
struct Endpoint { std::string host, installationId; uint16_t port = 0; };
bool parseEndpoint(const std::string& url, Endpoint& out);
struct JsonResponse {
    int status = 0;
    JsonDoc body;
    std::string fingerprint;
};
JsonResponse requestJson(const Endpoint& endpoint, const std::string& path, const std::string& body = {},
                         const std::string& fingerprint = {});
// The browser talks only to loopback. The proxy pins the remote certificate
// before sending the per-request credential, and never places it in a URL.
class ViewerProxy {
public:
    ViewerProxy(Endpoint endpoint, std::string fingerprint, std::string credential, std::string authenticatedTailscaleUrl = {});
    ~ViewerProxy();
    bool start();
    std::wstring url() const;
private:
    Endpoint endpoint_;
    std::string fingerprint_, credential_;
    std::string tailscaleUrl_;
    http::Server server_;
    std::thread thread_;
    int port_ = 0;
};
}
