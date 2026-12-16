#include "LanHost.h"
#include "DirectNetwork.h"
#include <windows.h>
#include <bcrypt.h>

namespace tv::lan {
namespace {
void json(http::Response& response, const MutJsonDoc& body, int status = 200) {
    response.status = status; response.set_content(body.dump(), "application/json");
}
void error(http::Response& response, const char* text, int status) {
    auto body = MutJsonDoc::object(); body.root().set("error", text); json(response, body, status);
}
bool hexId(const std::string& value) {
    return value.size() == 32 && value.find_first_not_of("0123456789abcdef") == std::string::npos;
}
bool unlocked() {
    HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desktop) return false;
    wchar_t name[128]; DWORD length = 0;
    bool result = GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), &length) && _wcsicmp(name, L"Default") == 0;
    CloseDesktop(desktop); return result;
}
}
const char* requestStateName(RequestState state) {
    switch (state) {
    case RequestState::Pending: return "pending";
    case RequestState::Accepted: return "accepted";
    case RequestState::Denied: return "denied";
    case RequestState::Cancelled: return "cancelled";
    case RequestState::Expired: return "expired";
    default: return "failed";
    }
}
std::string comparisonCode(const std::string& fingerprint, const std::string& nonce, const std::string& requestId) {
    std::string input = "TailRemote-LAN-1:" + fingerprint + ":" + nonce + ":" + requestId;
    unsigned char hash[32];
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<PUCHAR>(input.data()),
        static_cast<ULONG>(input.size()), hash, sizeof(hash)) != ERROR_SUCCESS) return {};
    constexpr char hex[] = "0123456789ABCDEF";
    std::string code;
    for (size_t i = 0; i < 4; ++i) { if (i == 2) code += '-'; code += hex[hash[i] >> 4]; code += hex[hash[i] & 15]; }
    return code;
}
Host::Host(std::function<bool()> sharing, std::function<bool()> enableSharing,
           std::function<void(http::Server&)> registerViewer, std::string installationIdOverride, std::function<std::string()> tailscaleRoute)
    : sharing_(std::move(sharing)), enableSharing_(std::move(enableSharing)), registerViewer_(std::move(registerViewer)),
      tailscaleRoute_(std::move(tailscaleRoute)), installationId_(std::move(installationIdOverride)) {}
Host::~Host() { stop(); }
bool Host::start(bool advertise, const char* bindAddress, uint16_t preferredPort) {
    if (thread_.joinable()) return true;
    if (installationId_.empty()) installationId_ = installationId();
    if (installationId_.empty()) return false;
    identity_ = std::make_shared<TlsIdentity>(advertise ? installationId_ : std::string());
    if (!identity_->valid()) return false;
    server_.setTlsIdentity(identity_);
    server_.set_pre_routing_handler([this](const http::Request& request, http::Response& response) {
        bool sameSubnet = request.remote_addr == "127.0.0.1";
        for (const auto& interface : wol::activeLanInterfaces())
            if (wol::ipInSubnet(request.remote_addr, interface.subnet)) { sameSubnet = true; break; }
        if (!sameSubnet) {
            error(response, "Local network connection required", 403); return http::Server::HandlerResponse::Handled;
        }
        if (request.path.starts_with("/api/lan/") && request.contentLength > 4096) {
            error(response, "Request body too large", 413); return http::Server::HandlerResponse::Handled;
        }
        if (request.path.starts_with("/api/lan/")) return http::Server::HandlerResponse::Unhandled;
        if (request.path == "/api/settings" || request.path == "/api/direct" || request.path == "/api/peers") {
            error(response, "Local settings required", 403); return http::Server::HandlerResponse::Handled;
        }
        auto authorization = request.get_header_value("Authorization");
        if (sharing_() && authorization.starts_with("Bearer "))
            request.lanGrantActive = approvals_.authorize(request.remote_addr, authorization.substr(7),
                request.method == "POST" && request.path == "/api/offer", request.lanOwner);
        if (!request.lanGrantActive) {
            error(response, "LAN approval required", 401); return http::Server::HandlerResponse::Handled;
        }
        if (request.method != "GET" && request.method != "HEAD" && request.path != "/api/files/upload") {
            if (request.has_header("Transfer-Encoding")) {
                error(response, "Chunked control request is not supported", 411); return http::Server::HandlerResponse::Handled;
            }
            uint64_t limit = request.path == "/api/clipboard" ? 4 * 1024 * 1024 : 512 * 1024;
            if (request.contentLength > limit) { error(response, "Request body too large", 413); return http::Server::HandlerResponse::Handled; }
        }
        return http::Server::HandlerResponse::Unhandled;
    });
    server_.Get("/api/lan/device", [this](const http::Request&, http::Response& response) {
        auto doc = MutJsonDoc::object();
        doc.root().set("service", "tailremote").set("version", kProtocolVersion)
            .set("installationId", installationId_).set("name", deviceName()).set("deviceType", deviceType())
            .set("sharing", sharing_()).set("acceptsRequests", approvals_.receiving() && !approvals_.paused()).set("rememberAvailable", true);
        if (tailscaleRoute_) doc.root().set("tailscaleUrl", tailscaleRoute_());
        json(response, doc);
    });
    server_.Post("/api/lan/request", [this](const http::Request& request, http::Response& response) {
        if (request.body.size() > 4096) return error(response, "Request too large", 413);
        auto doc = JsonDoc::parse(request.body); auto body = doc.root();
        ConnectionRequest item;
        item.nonce = body.str("nonce"); item.installationId = body.str("installationId");
        item.name = body.str("name"); item.peer = request.remote_addr;
        if (!hexId(item.nonce) || !hexId(item.installationId) || item.name.empty() || item.name.size() > 128 ||
            item.name.find_first_of("\r\n\t") != std::string::npos) return error(response, "Invalid request", 400);
        item.id = generateDirectToken();
        item.code = comparisonCode(identity_->fingerprint(), item.nonce, item.id);
        if (item.code.empty() || !approvals_.start(item, GetTickCount64())) return error(response, "Requests unavailable or rate limited", 429);
        auto out = MutJsonDoc::object(); out.root().set("requestId", item.id).set("expiresIn", 30);
        json(response, out, 202);
    });
    server_.Post("/api/lan/poll", [this](const http::Request& request, http::Response& response) {
        if (request.body.size() > 4096) return error(response, "Request too large", 413);
        auto doc = JsonDoc::parse(request.body); auto body = doc.root(); ConnectionRequest item;
        if (!approvals_.poll(body.str("requestId"), request.remote_addr, body.str("nonce"), GetTickCount64(), item))
            return error(response, "Unknown request", 404);
        auto out = MutJsonDoc::object(); out.root().set("state", requestStateName(item.state));
        if (item.state == RequestState::Accepted) out.root().set("credential", item.credential)
            .set("rememberCredential", item.rememberCredential).set("remembered", !item.rememberCredential.empty());
        json(response, out);
    });
    server_.Post("/api/lan/cancel", [this](const http::Request& request, http::Response& response) {
        if (request.body.size() > 4096) return error(response, "Request too large", 413);
        auto doc = JsonDoc::parse(request.body); auto body = doc.root();
        bool cancelled = approvals_.cancel(body.str("requestId"), request.remote_addr, body.str("nonce"), GetTickCount64());
        auto out = MutJsonDoc::object(); out.root().set("cancelled", cancelled); json(response, out);
    });
    server_.Post("/api/lan/resume", [this](const http::Request& request, http::Response& response) {
        if (request.body.size() > 4096) return error(response, "Request too large", 413);
        auto doc = JsonDoc::parse(request.body); auto body = doc.root();
        auto id = body.str("installationId"), proof = body.str("credential"), nonce = body.str("nonce");
        if (!hexId(id) || !hexId(nonce) || proof.size() != 64) return error(response, "Invalid remembered request", 400);
        for (auto permission : permissions_.list()) {
            if (permission.outgoing || permission.installationId != id || !permission.autoConnect || !constantTimeEqual(permission.credential, proof)) continue;
            if (!sharing_() && !permission.autoEnableSharing) return error(response, "Fresh approval required to enable sharing", 409);
            ConnectionRequest item; item.id = generateDirectToken(); item.peer = request.remote_addr; item.installationId = id;
            item.name = permission.name; item.nonce = nonce;
            if (!approvals_.start(item, GetTickCount64(), true) || !approvals_.decide(item.id, true, true, GetTickCount64(),
                [&] { return sharing_() || (permission.autoEnableSharing && enableSharing_()); }, [] { return generateDirectToken(); }, true))
                return error(response, "Remembered connection unavailable", 403);
            ConnectionRequest granted; approvals_.poll(item.id, item.peer, nonce, GetTickCount64(), granted);
            permission.lastConnected = unixTimeMs(); permissions_.put(permission);
            auto out = MutJsonDoc::object(); out.root().set("credential", granted.credential).set("state", "accepted"); json(response, out); return;
        }
        error(response, "Fresh approval required", 401);
    });
    server_.Get("/api/lan-private/wake", [](const http::Request&, http::Response& response) {
        auto out = MutJsonDoc::array();
        for (const auto& interface : wol::activeLanInterfaces()) out.root().pushObj().set("mac", interface.mac)
            .set("ip", interface.ip).set("broadcast", interface.broadcast).set("subnet", interface.subnet);
        json(response, out);
    });
    registerViewer_(server_);
    int port = advertise && preferredPort && server_.bind_to_port(bindAddress, preferredPort) ? preferredPort : server_.bind_to_any_port(bindAddress);
    if (port <= 0) return false;
    port_ = static_cast<uint16_t>(port);
    thread_ = std::thread([this] { server_.listen_after_bind(); });
    if (advertise) advertisement_ = std::make_unique<Advertisement>(port_);
    return true;
}
void Host::stop() {
    std::lock_guard lock(advertisementMutex_);
    advertisement_.reset();
    approvals_.setPaused(true);
    server_.stop();
    if (thread_.joinable()) thread_.join();
    port_ = 0;
}
void Host::refreshAdvertisement() {
    std::lock_guard lock(advertisementMutex_);
    advertisement_.reset();
    if (port_ && discoveryEnabled()) advertisement_ = std::make_unique<Advertisement>(port_);
}
bool Host::authorizeFallback(const http::Request& request) {
    if (!sharing_()) return false;
    request.lanGrantActive = approvals_.authorize("", request.get_header_value("X-TailRemote-LAN-Grant"),
        request.method == "POST" && request.path == "/api/offer", request.lanOwner);
    return static_cast<bool>(request.lanGrantActive);
}
bool Host::decide(const std::string& id, bool accept, bool remember, bool* remembered) {
    if (remembered) *remembered = false;
    return approvals_.decide(id, accept, unlocked(), GetTickCount64(), enableSharing_, [] { return generateDirectToken(); }, false,
        [&](ConnectionRequest& selected) {
            if (!remember) return;
            Permission permission; permission.installationId = selected.installationId; permission.name = selected.name;
            permission.lastConnected = unixTimeMs();
            permission.credential = generateDirectToken() + generateDirectToken();
            if (permissions_.put(permission)) { selected.rememberCredential = permission.credential; if (remembered) *remembered = true; }
        });
}
}
