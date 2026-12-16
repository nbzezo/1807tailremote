#include "TailHTTP.h"
#include "LanTls.h"
#include "DirectNetwork.h"
#include <windows.h>
#include <winhttp.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <ws2tcpip.h>
#include <cstdio>
#include <cstdlib>
#include <thread>
static void check(bool ok, const char* message) {
    if (!ok) { std::fprintf(stderr, "%s (Win32 %lu)\n", message, GetLastError()); std::exit(1); }
}
int main() {
    std::string savedCertificate, persistentFingerprint;
    auto persistentId = tv::generateDirectToken();
    {
        tv::lan::TlsIdentity persistent(persistentId, [&] { return savedCertificate; }, [&](const std::string& value) { savedCertificate = value; return true; });
        check(persistent.valid(), "create persistent TLS identity"); persistentFingerprint = persistent.fingerprint();
    }
    {
        tv::lan::TlsIdentity restarted(persistentId, [&] { return savedCertificate; }, [&](const std::string& value) { savedCertificate = value; return true; });
        check(restarted.valid() && restarted.fingerprint() == persistentFingerprint, "certificate fingerprint survives host restart");
    }
    std::wstring container = L"TailRemote-LAN-" + std::wstring(persistentId.begin(), persistentId.end());
    HCRYPTPROV deleted = 0;
    check(CryptAcquireContextW(&deleted, container.c_str(), MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_DELETEKEYSET | CRYPT_SILENT) != FALSE, "remove test-owned persistent key");
    std::fprintf(stderr, "TLS: creating identity\n");
    auto identity = std::make_shared<tv::lan::TlsIdentity>();
    check(identity->valid(), "create ephemeral Schannel identity");
    std::fprintf(stderr, "TLS: identity ready\n");
    check(identity->fingerprint().size() == 64, "SHA256 certificate fingerprint");
    tv::http::Server server;
    server.setTlsIdentity(identity);
    server.Post("/echo", [](const tv::http::Request& request, tv::http::Response& response) {
        response.set_content(request.body, "application/octet-stream");
    });
    int port = server.bind_to_any_port("127.0.0.1");
    check(port > 0, "bind TLS fixture");
    std::thread worker([&] { server.listen_after_bind(); });
    std::fprintf(stderr, "TLS: listener ready\n");
    auto session = WinHttpOpen(L"TailRemote TLS test", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
    check(session != nullptr, "WinHTTP session");
    WinHttpSetTimeouts(session, 5000, 5000, 5000, 5000);
    auto connection = WinHttpConnect(session, L"127.0.0.1", static_cast<INTERNET_PORT>(port), 0);
    check(connection != nullptr, "WinHTTP connection");
    auto request = WinHttpOpenRequest(connection, L"POST", L"/echo", nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE);
    check(request != nullptr, "WinHTTP TLS request");
    // Fixture accepts its ephemeral certificate only to exercise TLS. Production
    // must compare the fingerprint on both machines before releasing credentials.
    DWORD flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID;
    check(WinHttpSetOption(request, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags)) != FALSE, "fixture self-signed certificate");
    std::string payload(100000, 'x'); payload[16384] = 'y';
    check(WinHttpSendRequest(request, nullptr, 0, payload.data(), static_cast<DWORD>(payload.size()),
        static_cast<DWORD>(payload.size()), 0) != FALSE, "send TLS records");
    std::fprintf(stderr, "TLS: request sent\n");
    check(WinHttpReceiveResponse(request, nullptr) != FALSE, "receive TLS response");
    std::fprintf(stderr, "TLS: response headers\n");
    PCCERT_CONTEXT certificate = nullptr; DWORD size = sizeof(certificate);
    check(WinHttpQueryOption(request, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &certificate, &size) != FALSE, "inspect peer certificate");
    BYTE hash[32]; size = sizeof(hash);
    check(CryptHashCertificate2(BCRYPT_SHA256_ALGORITHM, 0, nullptr, certificate->pbCertEncoded,
        certificate->cbCertEncoded, hash, &size) != FALSE, "hash peer certificate");
    std::string fingerprint; constexpr char hex[] = "0123456789abcdef";
    for (BYTE b : hash) { fingerprint += hex[b >> 4]; fingerprint += hex[b & 15]; }
    check(fingerprint == identity->fingerprint(), "server fingerprint matches TLS peer");
    CertFreeCertificateContext(certificate);
    std::string body; char buffer[8192]; DWORD count = 0;
    while (WinHttpReadData(request, buffer, sizeof(buffer), &count) && count) body.append(buffer, count);
    check(body == payload, "fragmented TLS request and response preserve bytes");
    std::fprintf(stderr, "TLS: response verified\n");
    WinHttpCloseHandle(request); WinHttpCloseHandle(connection); WinHttpCloseHandle(session);
    auto connectSocket = [&] {
        SOCKET socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in address{}; address.sin_family = AF_INET; address.sin_port = htons(static_cast<u_short>(port));
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        check(::connect(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "native client TCP connection");
        return socket;
    };
    SOCKET socket = connectSocket();
    {
        tv::lan::TlsConnection pinned(socket, L"localhost", identity->fingerprint());
        check(pinned.handshake(), "native TLS client pins certificate before application bytes");
        std::string wire = "POST /echo HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\nContent-Length: " +
            std::to_string(payload.size()) + "\r\n\r\n" + payload;
        size_t sent = 0;
        while (sent < wire.size()) { int n = pinned.write(wire.data() + sent, static_cast<int>(wire.size() - sent)); check(n > 0, "native TLS write"); sent += n; }
        std::string received; int n = 0;
        while ((n = pinned.read(buffer, sizeof(buffer))) > 0) { received.append(buffer, n); check(received.size() < 200000, "bounded native response"); }
        check(received.ends_with(payload), "native pinned TLS round trip");
    }
    closesocket(socket);
    socket = connectSocket();
    {
        tv::lan::TlsConnection impostor(socket, L"localhost", std::string(64, '0'));
        check(!impostor.handshake(), "mismatched TLS identity is rejected before credentials");
    }
    closesocket(socket);
    server.stop(); worker.join();
    std::puts("LAN TLS round-trip tests passed");
}
