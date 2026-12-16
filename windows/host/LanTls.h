#pragma once
#include <winsock2.h>
#include <memory>
#include <functional>
#include <string>

namespace tv::lan {
// Server TLS identity (ephemeral when no installation ID is supplied).
// The fingerprint must be compared out of band before
// releasing a credential; an untrusted self-signed certificate is not identity.
class TlsIdentity {
public:
    explicit TlsIdentity(std::string installationId = {}, std::function<std::string()> loadCertificate = {},
                         std::function<bool(const std::string&)> saveCertificate = {});
    ~TlsIdentity();
    TlsIdentity(const TlsIdentity&) = delete;
    bool valid() const;
    std::string fingerprint() const;
private:
    struct State;
    std::unique_ptr<State> state_;
    friend class TlsConnection;
};
class TlsConnection {
public:
    TlsConnection(SOCKET socket, TlsIdentity& identity);
    TlsConnection(SOCKET socket, std::wstring host, std::string expectedFingerprint = {});
    ~TlsConnection();
    bool handshake();
    int read(char* data, int capacity);
    int write(const char* data, int size);
    std::string peerFingerprint() const;
    bool identityMismatch() const;
private:
    bool clientHandshake();
    struct State;
    std::unique_ptr<State> state_;
};
}
