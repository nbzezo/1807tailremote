#pragma once
#include <algorithm>
#include <atomic>
#include <memory>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace tv::lan {
enum class RequestState { Pending, Accepted, Denied, Cancelled, Expired, Failed };
struct ConnectionRequest {
    std::string id, peer, name, installationId, nonce, code, credential, rememberCredential;
    uint64_t created = 0;
    RequestState state = RequestState::Pending;
    std::shared_ptr<std::atomic_bool> active, offerClaimed;
};
// All approval decisions are local. Remote identity fields are labels only.
class ApprovalQueue {
public:
    static constexpr uint64_t timeoutMs = 30000;
    bool start(ConnectionRequest request, uint64_t now, bool remembered = false) {
        std::lock_guard lock(mutex_);
        expire(now);
        if (paused_ || (!receiving_ && !remembered) || request.id.empty() || request.peer.empty() ||
            request.nonce.size() != 32 || request.name.size() > 128 || request.installationId.size() != 32) return false;
        if (std::find(blocked_.begin(), blocked_.end(), request.installationId) != blocked_.end()) return false;
        size_t recent = 0;
        for (const auto& item : requests_) {
            if (item.id == request.id) return false;
            if (item.peer != request.peer) continue;
            if (item.state == RequestState::Pending) return false;
            if (now >= item.created && now - item.created < 60000) ++recent;
        }
        if (recent >= 5) return false;
        requests_.erase(std::remove_if(requests_.begin(), requests_.end(), [&](const auto& item) {
            return item.state != RequestState::Pending &&
                (item.state != RequestState::Accepted || !item.active || !item.active->load()) &&
                now >= item.created && now - item.created >= 60000;
        }), requests_.end());
        if (requests_.size() >= 128) return false;
        request.created = now; request.state = RequestState::Pending;
        request.credential.clear();
        requests_.push_back(std::move(request));
        return true;
    }
    std::vector<ConnectionRequest> pending(uint64_t now) {
        std::lock_guard lock(mutex_); expire(now);
        std::vector<ConnectionRequest> result;
        for (const auto& item : requests_) if (item.state == RequestState::Pending) result.push_back(item);
        return result;
    }
    std::vector<ConnectionRequest> history(uint64_t now) {
        std::lock_guard lock(mutex_); expire(now); auto result = requests_;
        for (auto& item : result) { item.credential.clear(); item.rememberCredential.clear(); item.active.reset(); item.offerClaimed.reset(); }
        return result;
    }
    bool receiving() { std::lock_guard lock(mutex_); return receiving_; }
    bool paused() { std::lock_guard lock(mutex_); return paused_; }
    std::vector<std::string> blocked() { std::lock_guard lock(mutex_); return blocked_; }
    bool decide(const std::string& id, bool accept, bool unlocked, uint64_t now,
                const std::function<bool()>& enableSharing, const std::function<std::string()>& randomCredential, bool remembered = false,
                const std::function<void(ConnectionRequest&)>& beforeAccepted = {}) {
        std::lock_guard lock(mutex_); expire(now);
        if (!unlocked || paused_ || (!receiving_ && !remembered)) return false;
        for (auto& item : requests_) if (item.id == id && item.state == RequestState::Pending) {
            if (!accept) { item.state = RequestState::Denied; return true; }
            // Generate before switching global sharing, so RNG failure cannot enable access.
            auto credential = randomCredential();
            if (credential.empty() || !enableSharing()) { item.state = RequestState::Failed; return false; }
            item.active = std::make_shared<std::atomic_bool>(true);
            item.offerClaimed = std::make_shared<std::atomic_bool>(false);
            if (beforeAccepted) beforeAccepted(item);
            item.credential = std::move(credential); item.state = RequestState::Accepted;
            return true;
        }
        return false;
    }
    bool poll(const std::string& id, const std::string& peer, const std::string& nonce,
              uint64_t now, ConnectionRequest& out) {
        std::lock_guard lock(mutex_); expire(now);
        for (const auto& item : requests_) if (item.id == id && item.peer == peer && item.nonce == nonce) {
            out = item; return true;
        }
        return false;
    }
    bool remember(const std::string& id, std::string credential) {
        std::lock_guard lock(mutex_);
        for (auto& item : requests_) if (item.id == id && item.state == RequestState::Accepted) {
            item.rememberCredential = std::move(credential); return true;
        }
        return false;
    }
    bool cancel(const std::string& id, const std::string& peer, const std::string& nonce, uint64_t now) {
        std::lock_guard lock(mutex_); expire(now);
        for (auto& item : requests_) if (item.id == id && item.peer == peer && item.nonce == nonce &&
            (item.state == RequestState::Pending || (item.state == RequestState::Accepted && item.offerClaimed && !item.offerClaimed->load()))) {
            item.state = RequestState::Cancelled; item.credential.clear(); if (item.active) *item.active = false; return true;
        }
        return false;
    }
    void setReceiving(bool receiving) {
        std::lock_guard lock(mutex_); receiving_ = receiving;
        if (!receiving) invalidatePending();
    }
    void setPaused(bool paused) {
        std::lock_guard lock(mutex_); paused_ = paused;
        if (paused) for (auto& item : requests_) { item.state = RequestState::Cancelled; item.credential.clear(); if (item.active) *item.active = false; }
    }
    void block(const std::string& installationId) {
        std::lock_guard lock(mutex_);
        if (std::find(blocked_.begin(), blocked_.end(), installationId) == blocked_.end()) blocked_.push_back(installationId);
        for (auto& item : requests_) if (item.installationId == installationId) { item.state = RequestState::Cancelled; item.credential.clear(); if (item.active) *item.active = false; }
    }
    std::vector<std::string> revokeInstallation(const std::string& installationId) {
        std::lock_guard lock(mutex_); std::vector<std::string> owners;
        for (auto& item : requests_) if (item.installationId == installationId) {
            owners.push_back("lan:" + item.id); item.state = RequestState::Cancelled;
            item.credential.clear(); item.rememberCredential.clear(); if (item.active) *item.active = false;
        }
        return owners;
    }
    void unblock(const std::string& installationId) {
        std::lock_guard lock(mutex_);
        blocked_.erase(std::remove(blocked_.begin(), blocked_.end(), installationId), blocked_.end());
    }
    bool authorized(const std::string& peer, const std::string& credential) {
        std::string owner;
        return static_cast<bool>(authorize(peer, credential, false, owner));
    }
    std::shared_ptr<std::atomic_bool> authorize(const std::string& peer, const std::string& credential, bool newOffer, std::string& owner) {
        std::lock_guard lock(mutex_);
        if (paused_ || credential.empty()) return {};
        for (const auto& item : requests_) {
            if (item.state != RequestState::Accepted || (!peer.empty() && item.peer != peer) || item.credential.size() != credential.size()) continue;
            unsigned char difference = 0;
            for (size_t i = 0; i < credential.size(); ++i) difference |= credential[i] ^ item.credential[i];
            if (!difference && item.active && item.active->load()) {
                if (newOffer) *item.offerClaimed = true;
                owner = "lan:" + item.id;
                return item.active;
            }
        }
        return {};
    }
private:
    void expire(uint64_t now) {
        for (auto& item : requests_) if (item.state == RequestState::Pending && now >= item.created && now - item.created >= timeoutMs)
            item.state = RequestState::Expired;
    }
    void invalidatePending() {
        for (auto& item : requests_) if (item.state == RequestState::Pending) item.state = RequestState::Cancelled;
    }
    std::mutex mutex_;
    std::vector<ConnectionRequest> requests_;
    std::vector<std::string> blocked_;
    bool paused_ = false, receiving_ = true;
};
}
