#pragma once
#include "LanApproval.h"
#include "LanDiscovery.h"
#include "LanTls.h"
#include "LanCredentials.h"
#include "TailHTTP.h"
#include <thread>
namespace tv::lan {
class Host {
public:
    Host(std::function<bool()> sharing, std::function<bool()> enableSharing,
         std::function<void(http::Server&)> registerViewer, std::string installationIdOverride = {}, std::function<std::string()> tailscaleRoute = {});
    ~Host();
    bool start(bool advertise = true, const char* bindAddress = "0.0.0.0", uint16_t preferredPort = 7445);
    void stop();
    ApprovalQueue& approvals() { return approvals_; }
    uint16_t port() const { return port_; }
    std::string fingerprint() const { return identity_ ? identity_->fingerprint() : std::string(); }
    bool decide(const std::string& id, bool accept, bool remember = false, bool* remembered = nullptr);
    CredentialVault& permissions() { return permissions_; }
    void refreshAdvertisement();
    bool authorizeFallback(const http::Request& request);
private:
    std::shared_ptr<TlsIdentity> identity_;
    http::Server server_;
    ApprovalQueue approvals_;
    CredentialVault permissions_;
    std::thread thread_;
    std::unique_ptr<Advertisement> advertisement_;
    std::mutex advertisementMutex_;
    std::function<bool()> sharing_, enableSharing_;
    std::function<void(http::Server&)> registerViewer_;
    std::function<std::string()> tailscaleRoute_;
    uint16_t port_ = 0;
    std::string installationId_;
};
std::string comparisonCode(const std::string& fingerprint, const std::string& nonce, const std::string& requestId);
const char* requestStateName(RequestState state);
}
