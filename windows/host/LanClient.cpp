#include "LanClient.h"
#include "WakeOnLAN.h"
#include "I18n.h"
#include "ServePorts.h"
#include <winhttp.h>
#include <ws2tcpip.h>
#include <algorithm>
#include <charconv>

namespace tv::lan {
namespace {
std::string lower(std::string value) { for (char& c : value) if (c >= 'A' && c <= 'Z') c += 'a' - 'A'; return value; }
std::string encode(std::string_view value, bool path = false) {
    constexpr char hex[] = "0123456789ABCDEF"; std::string out;
    for (unsigned char c : value) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~' || (path && c == '/')) out += c;
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    }
    return out;
}
struct Exchange {
    SOCKET socket = INVALID_SOCKET;
    std::unique_ptr<TlsConnection> tls;
    int status = 0;
    uint64_t remaining = 0;
    http::Fields headers;
    bool identityMismatch = false;
    ~Exchange() { tls.reset(); if (socket != INVALID_SOCKET) closesocket(socket); }
    bool connect(const Endpoint& endpoint, const std::string& pin) {
        if (endpoint.host.empty() || !endpoint.port) return false;
        addrinfo hints{}, *addresses = nullptr; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(endpoint.host.c_str(), std::to_string(endpoint.port).c_str(), &hints, &addresses)) return false;
        for (auto* address = addresses; address; address = address->ai_next) {
            auto* ip = reinterpret_cast<sockaddr_in*>(address->ai_addr); char text[INET_ADDRSTRLEN];
            if (!inet_ntop(AF_INET, &ip->sin_addr, text, sizeof(text))) continue;
            bool local = ntohl(ip->sin_addr.s_addr) == INADDR_LOOPBACK;
            for (const auto& interface : wol::activeLanInterfaces()) if (wol::ipInSubnet(text, interface.subnet)) local = true;
            if (!local) continue;
            SOCKET candidate = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (candidate == INVALID_SOCKET) continue;
            u_long nonblocking = 1; ioctlsocket(candidate, FIONBIO, &nonblocking);
            int result = ::connect(candidate, address->ai_addr, static_cast<int>(address->ai_addrlen));
            if (result != 0 && WSAGetLastError() == WSAEWOULDBLOCK) {
                fd_set writable; FD_ZERO(&writable); FD_SET(candidate, &writable); timeval timeout{2, 0};
                result = select(0, nullptr, &writable, nullptr, &timeout) > 0 ? 0 : -1;
                int error = 0, size = sizeof(error);
                if (result == 0 && (getsockopt(candidate, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size) || error)) result = -1;
            }
            nonblocking = 0; ioctlsocket(candidate, FIONBIO, &nonblocking);
            if (result) { closesocket(candidate); continue; }
            socket = candidate; DWORD timeout = 10000;
            setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&timeout), sizeof(timeout));
            setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<char*>(&timeout), sizeof(timeout));
            break;
        }
        freeaddrinfo(addresses);
        if (socket == INVALID_SOCKET) return false;
        tls = std::make_unique<TlsConnection>(socket, std::wstring(endpoint.host.begin(), endpoint.host.end()), pin);
        bool connected = tls->handshake(); identityMismatch = tls->identityMismatch(); return connected;
    }
    bool write(std::string_view bytes) {
        while (!bytes.empty()) { int n = tls->write(bytes.data(), static_cast<int>(std::min<size_t>(65536, bytes.size()))); if (n <= 0) return false; bytes.remove_prefix(n); }
        return true;
    }
    bool responseHeaders() {
        std::string header; char c;
        while (header.size() < 65536) {
            if (tls->read(&c, 1) != 1) return false;
            header += c; if (header.ends_with("\r\n\r\n")) break;
        }
        if (!header.ends_with("\r\n\r\n") || !header.starts_with("HTTP/1.1 ") || header.size() < 12) return false;
        auto parsed = std::from_chars(header.data() + 9, header.data() + 12, status);
        if (parsed.ec != std::errc{} || status < 100 || status > 599) return false;
        size_t pos = header.find("\r\n") + 2; bool length = false;
        while (pos < header.size() - 2) {
            auto end = header.find("\r\n", pos); auto colon = header.find(':', pos);
            if (end == std::string::npos || colon >= end) return false;
            auto key = lower(header.substr(pos, colon - pos)); size_t valueStart = colon + 1;
            while (valueStart < end && (header[valueStart] == ' ' || header[valueStart] == '\t')) ++valueStart;
            auto value = header.substr(valueStart, end - valueStart);
            if (key == "content-length") {
                if (length) return false;
                auto number = std::from_chars(value.data(), value.data() + value.size(), remaining);
                if (number.ec != std::errc{} || number.ptr != value.data() + value.size()) return false;
                length = true;
            }
            if (key == "transfer-encoding") return false;
            headers[key] = std::move(value); pos = end + 2;
        }
        return length;
    }
    bool readBody(const http::Sink& sink) {
        char buffer[16384];
        while (remaining) {
            int n = tls->read(buffer, static_cast<int>(std::min<uint64_t>(remaining, sizeof(buffer))));
            if (n <= 0 || !sink(buffer, n)) return false;
            remaining -= n;
        }
        return true;
    }
};
struct TailnetExchange {
    HINTERNET session = nullptr, connection = nullptr, request = nullptr;
    uint64_t remaining = 0;
    ~TailnetExchange() {
        if (request) WinHttpCloseHandle(request);
        if (connection) WinHttpCloseHandle(connection);
        if (session) WinHttpCloseHandle(session);
    }
};
bool forwardTailnet(const Endpoint& endpoint, const std::string& credential, const http::Request& request,
                    http::Response& response, const http::ContentReader& read) {
    if (request.has_header("transfer-encoding") || request.contentLength > MAXDWORD) { response.status = 411; return true; }
    auto exchange = std::make_shared<TailnetExchange>();
    exchange->session = WinHttpOpen(L"TailRemote LAN fallback", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
    if (!exchange->session) return false;
    WinHttpSetTimeouts(exchange->session, 3000, 3000, 10000, 10000);
    std::wstring host(endpoint.host.begin(), endpoint.host.end());
    exchange->connection = WinHttpConnect(exchange->session, host.c_str(), endpoint.port, 0);
    if (!exchange->connection) return false;
    std::string target = encode(request.path, true); bool first = true;
    for (const auto& [key, value] : request.params) { target += first ? '?' : '&'; first = false; target += encode(key) + "=" + encode(value); }
    std::wstring path(target.begin(), target.end()), method(request.method.begin(), request.method.end());
    exchange->request = WinHttpOpenRequest(exchange->connection, method.c_str(), path.c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE);
    if (!exchange->request) return false;
    DWORD disable = WINHTTP_DISABLE_REDIRECTS;
    if (!WinHttpSetOption(exchange->request, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable))) return false;
    // WinHTTP's normal CA and hostname validation remains enabled. This route
    // came from the approved endpoint over its pinned TLS channel, not mDNS.
    std::string headers = "X-TailRemote-LAN-Grant: " + credential + "\r\nOrigin: https://" + endpoint.host + ":" + std::to_string(endpoint.port) + "\r\n";
    for (const auto& [key, value] : request.headers) {
        auto name = lower(key);
        if (name == "host" || name == "connection" || name == "authorization" || name == "origin" || name == "referer" || name == "cookie" ||
            name == "content-length" || name == "transfer-encoding" || name == "expect" || name == "x-tailremote-lan-grant") continue;
        headers += key + ": " + value + "\r\n";
    }
    auto wideHeaders = i18n::toWide(headers);
    if (!WinHttpSendRequest(exchange->request, wideHeaders.c_str(), static_cast<DWORD>(wideHeaders.size()), nullptr, 0,
        static_cast<DWORD>(request.contentLength), 0) || !read([&](const char* bytes, size_t size) {
            while (size) { DWORD sent = 0; if (!WinHttpWriteData(exchange->request, bytes, static_cast<DWORD>(std::min<size_t>(size, 65536)), &sent) || !sent) return false; bytes += sent; size -= sent; }
            return true;
        }) || !WinHttpReceiveResponse(exchange->request, nullptr)) return false;
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(exchange->request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr)) return false;
    size = 0;
    WinHttpQueryHeaders(exchange->request, WINHTTP_QUERY_RAW_HEADERS_CRLF, nullptr, nullptr, &size, nullptr);
    if (!size || size > 65536) return false;
    std::wstring raw(size / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(exchange->request, WINHTTP_QUERY_RAW_HEADERS_CRLF, nullptr, raw.data(), &size, nullptr)) return false;
    auto text = i18n::toUtf8(raw); size_t pos = text.find("\r\n") + 2; bool haveLength = false;
    while (pos < text.size()) {
        auto end = text.find("\r\n", pos); if (end == std::string::npos || end == pos) break;
        auto colon = text.find(':', pos); if (colon >= end) return false;
        auto key = lower(text.substr(pos, colon - pos)); size_t start = colon + 1;
        while (start < end && text[start] == ' ') ++start;
        auto value = text.substr(start, end - start);
        if (key == "content-length") {
            auto parsed = std::from_chars(value.data(), value.data() + value.size(), exchange->remaining);
            if (haveLength || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) return false;
            haveLength = true;
        } else if (key != "connection" && key != "set-cookie" && key != "transfer-encoding") response.set_header(key, value);
        pos = end + 2;
    }
    if (!haveLength) return false;
    response.status = static_cast<int>(status); response.fileSize = exchange->remaining;
    response.provider = [exchange](const http::Sink& sink) {
        char buffer[16384];
        while (exchange->remaining) {
            DWORD count = 0;
            if (!WinHttpReadData(exchange->request, buffer, static_cast<DWORD>(std::min<uint64_t>(exchange->remaining, sizeof(buffer))), &count) || !count || !sink(buffer, count)) return false;
            exchange->remaining -= count;
        }
        return true;
    };
    return true;
}
}
bool parseEndpoint(const std::string& url, Endpoint& out) {
    if (!url.starts_with("https://")) return false;
    auto value = url.substr(8); auto colon = value.rfind(':');
    if (colon == std::string::npos || colon == 0 || value.find_first_of("/?#@\\") != std::string::npos) return false;
    std::string host = value.substr(0, colon); unsigned port = 0;
    if (host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != std::string::npos) return false;
    auto parsed = std::from_chars(value.data() + colon + 1, value.data() + value.size(), port);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || !port || port > 65535) return false;
    out.host = std::move(host); out.port = static_cast<uint16_t>(port); return true;
}
JsonResponse requestJson(const Endpoint& endpoint, const std::string& path, const std::string& body, const std::string& fingerprint) {
    JsonResponse response;
    if (!path.starts_with("/api/lan/") || path.find_first_of("\r\n ") != std::string::npos || body.size() > 4096) return response;
    WSADATA data; if (WSAStartup(MAKEWORD(2,2), &data)) return response;
    { // Dispose of sockets before balancing WSAStartup.
        Exchange exchange;
        if (exchange.connect(endpoint, fingerprint)) {
            std::string wire = (body.empty() ? "GET " : "POST ") + path + " HTTP/1.1\r\nHost: " + endpoint.host + ":" +
                std::to_string(endpoint.port) + "\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
            if (exchange.write(wire) && exchange.responseHeaders() && exchange.remaining <= 65536) {
                std::string payload;
                if (exchange.readBody([&](const char* bytes, size_t size) { payload.append(bytes, size); return true; })) {
                    response.status = exchange.status; response.fingerprint = exchange.tls->peerFingerprint(); response.body = JsonDoc::parse(payload);
                }
            }
        }
    }
    WSACleanup(); return response;
}
ViewerProxy::ViewerProxy(Endpoint endpoint, std::string fingerprint, std::string credential, std::string authenticatedTailscaleUrl)
    : endpoint_(std::move(endpoint)), fingerprint_(std::move(fingerprint)), credential_(std::move(credential)) {
    Endpoint fallback;
    if (parseEndpoint(authenticatedTailscaleUrl, fallback) && lower(fallback.host).ends_with(".ts.net") &&
        std::find(std::begin(kServePorts), std::end(kServePorts), fallback.port) != std::end(kServePorts)) tailscaleUrl_ = std::move(authenticatedTailscaleUrl);
}
ViewerProxy::~ViewerProxy() { server_.stop(); if (thread_.joinable()) thread_.join(); }
bool ViewerProxy::start() {
    if (fingerprint_.size() != 64 || credential_.empty()) return false;
    port_ = server_.bind_to_any_port("127.0.0.1"); if (port_ <= 0) return false;
    server_.set_fallback_handler([this](const http::Request& request, http::Response& response, const http::ContentReader& read) {
        const std::string localAuthority = "127.0.0.1:" + std::to_string(port_);
        if (request.get_header_value("Host") != localAuthority ||
            ((request.method != "GET" && request.method != "HEAD") && request.get_header_value("Origin") != "http://" + localAuthority)) {
            response.status = 403; return;
        }
        auto exchange = std::make_shared<Exchange>();
        if (!exchange->connect(endpoint_, fingerprint_)) {
            Endpoint fallback;
            if (!exchange->identityMismatch && parseEndpoint(tailscaleUrl_, fallback) && forwardTailnet(fallback, credential_, request, response, read)) return;
            response.status = 502; return;
        }
        std::string target = encode(request.path, true);
        bool first = true;
        for (const auto& [key, value] : request.params) { target += first ? '?' : '&'; first = false; target += encode(key) + "=" + encode(value); }
        const std::string authority = endpoint_.host + ":" + std::to_string(endpoint_.port);
        bool chunked = request.has_header("transfer-encoding");
        std::string wire = request.method + " " + target + " HTTP/1.1\r\nHost: " + authority + "\r\nConnection: close\r\nAuthorization: Bearer " + credential_ +
            "\r\nOrigin: https://" + authority + "\r\n" +
            (chunked ? "Transfer-Encoding: chunked\r\n" : "Content-Length: " + std::to_string(request.contentLength) + "\r\n");
        for (const auto& [key, value] : request.headers) {
            auto name = lower(key);
            if (name == "host" || name == "connection" || name == "authorization" || name == "origin" || name == "referer" || name == "cookie" ||
                name == "content-length" || name == "transfer-encoding" || name == "expect") continue;
            wire += key + ": " + value + "\r\n";
        }
        if (!exchange->write(wire + "\r\n") || !read([&](const char* bytes, size_t size) {
            if (!chunked) return exchange->write({bytes, size});
            char number[32]; auto result = std::to_chars(number, number + sizeof(number), size, 16);
            return result.ec == std::errc{} && exchange->write(std::string(number, result.ptr) + "\r\n") && exchange->write({bytes, size}) && exchange->write("\r\n");
        }) || (chunked && !exchange->write("0\r\n\r\n")) || !exchange->responseHeaders()) {
            response.status = 502; return;
        }
        response.status = exchange->status; response.fileSize = exchange->remaining;
        for (const auto& [key, value] : exchange->headers) if (key != "connection" && key != "content-length" && key != "set-cookie") response.set_header(key, value);
        response.provider = [exchange](const http::Sink& sink) { return exchange->readBody(sink); };
    });
    thread_ = std::thread([this] { server_.listen_after_bind(); }); return true;
}
std::wstring ViewerProxy::url() const { return L"http://127.0.0.1:" + std::to_wstring(port_); }
}
