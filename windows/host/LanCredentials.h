#pragma once
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
namespace tv::lan {
uint64_t unixTimeMs();
struct Permission {
    std::string installationId, name, credential, fingerprint;
    bool outgoing = false, autoConnect = true, autoEnableSharing = false;
    uint64_t lastConnected = 0;
};
// DPAPI protects the serialized vault. Callers must never log plaintext records.
class CredentialVault {
public:
    using Load = std::function<std::string()>;
    using Save = std::function<bool(const std::string&)>;
    CredentialVault(Load load = {}, Save save = {});
    std::vector<Permission> list();
    bool put(Permission permission);
    bool revoke(const std::string& installationId, bool outgoing);
    bool revokeAll();
private:
    bool load();
    bool save(const std::vector<Permission>& permissions);
    Load loader_; Save saver_;
    std::mutex mutex_;
    std::vector<Permission> permissions_;
    bool loaded_ = false;
};
}
