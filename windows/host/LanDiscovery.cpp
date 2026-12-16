#include <winsock2.h>
#include <windows.h>
#include <windns.h>
#include <bcrypt.h>
#include "LanDiscovery.h"
#include "SettingsStore.h"
#include <mutex>

namespace tv::lan {
struct Advertisement::State {
    DNS_SERVICE_REGISTER_REQUEST request{};
    DNS_SERVICE_CANCEL cancel{};
    HANDLE completed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD status = ERROR_GEN_FAILURE;
    bool registered = false;
    static void WINAPI complete(DWORD status, void* context, PDNS_SERVICE_INSTANCE instance) {
        auto* state = static_cast<State*>(context);
        state->status = status;
        if (instance) DnsServiceFreeInstance(instance);
        SetEvent(state->completed);
    }
    bool wait(DWORD result) {
        if (result != DNS_REQUEST_PENDING) { status = result; return result == ERROR_SUCCESS; }
        if (WaitForSingleObject(completed, 5000) != WAIT_OBJECT_0) {
            DnsServiceRegisterCancel(&cancel);
            // Cancellation completes the callback before its context may be destroyed.
            WaitForSingleObject(completed, INFINITE);
        }
        return status == ERROR_SUCCESS;
    }
    ~State() {
        if (registered) {
            ResetEvent(completed);
            wait(DnsServiceDeRegister(&request, &cancel));
        }
        if (request.pServiceInstance) DnsServiceFreeInstance(request.pServiceInstance);
        if (completed) CloseHandle(completed);
    }
};
Advertisement::Advertisement(uint16_t port) : state_(std::make_unique<State>()) {
    if (!port || !discoveryEnabled() || !state_->completed) return;
    auto id = installationId();
    if (id.empty()) return;
    std::wstring wideId(id.begin(), id.end());
    std::wstring instance = wideId + L"._tailremote._tcp.local";
    wchar_t computer[256]; DWORD length = 256;
    if (!GetComputerNameExW(ComputerNameDnsHostname, computer, &length)) return;
    std::wstring host = std::wstring(computer, length) + L".local";
    const wchar_t* keys[] = {L"version", L"id"};
    const wchar_t* values[] = {L"1", wideId.c_str()};
    auto& s = *state_;
    s.request.Version = DNS_QUERY_REQUEST_VERSION1;
    s.request.pServiceInstance = DnsServiceConstructInstance(instance.c_str(), host.c_str(), nullptr, nullptr,
        port, 0, 0, 2, keys, values);
    if (!s.request.pServiceInstance) return;
    s.request.pRegisterCompletionCallback = State::complete;
    s.request.pQueryContext = &s;
    s.request.unicastEnabled = FALSE;
    s.registered = s.wait(DnsServiceRegister(&s.request, &s.cancel));
}
Advertisement::~Advertisement() = default;
bool Advertisement::registered() const { return state_->registered; }
namespace {
std::string utf8(const wchar_t* value) {
    if (!value) return {};
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1 || n > 1024) return {};
    std::string result(n, '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, -1, result.data(), n, nullptr, nullptr)) return {};
    result.pop_back();
    return result;
}
bool validId(const std::string& id) {
    return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string::npos;
}
struct Records {
    PDNS_RECORDW value = nullptr;
    ~Records() { if (value) DnsRecordListFree(value, DnsFreeRecordList); }
    bool query(const wchar_t* name, WORD type) {
        return DnsQuery_W(name, type, DNS_QUERY_MULTICAST_ONLY | DNS_QUERY_BYPASS_CACHE,
                          nullptr, &value, nullptr) == ERROR_SUCCESS;
    }
};
}
std::string installationId() {
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    auto current = settings::read().root().str("lanInstallationId");
    if (validId(current)) return current;
    unsigned char random[16];
    if (BCryptGenRandom(nullptr, random, sizeof(random), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return {};
    constexpr char hex[] = "0123456789abcdef";
    std::string generated;
    for (auto b : random) { generated += hex[b >> 4]; generated += hex[b & 15]; }
    if (!settings::update([&](MutJsonVal root) { root.set("lanInstallationId", generated); })) return {};
    return generated;
}
bool discoveryEnabled() { return settings::read().root().boolean("lanDiscovery", true); }
bool setDiscoveryEnabled(bool enabled, std::string* error) {
    return settings::update([&](MutJsonVal root) { root.set("lanDiscovery", enabled); }, error);
}
std::vector<Candidate> discoverCandidates() {
    std::vector<Candidate> result;
    if (!discoveryEnabled()) return result;
    Records services;
    if (!services.query(kService, DNS_TYPE_PTR)) return result;
    const auto self = installationId();
    for (auto* p = services.value; p && result.size() < 128; p = p->pNext) {
        if (p->wType != DNS_TYPE_PTR || !p->dwTtl || !p->Data.PTR.pNameHost) continue;
        // Resolve only service names from our DNS-SD namespace.
        std::wstring instance(p->Data.PTR.pNameHost);
        constexpr std::wstring_view suffix = L"._tailremote._tcp.local";
        if (instance.ends_with(L".")) instance.pop_back();
        if (instance.size() <= suffix.size() ||
            _wcsicmp(instance.c_str() + instance.size() - suffix.size(), suffix.data()) != 0) continue;
        Records txt, srv;
        if (!txt.query(instance.c_str(), DNS_TYPE_TEXT) || !srv.query(instance.c_str(), DNS_TYPE_SRV)) continue;
        Candidate item;
        bool version = false;
        for (auto* r = txt.value; r; r = r->pNext) {
            if (r->wType != DNS_TYPE_TEXT || !r->dwTtl) continue;
            for (DWORD i = 0; i < r->Data.TXT.dwStringCount; ++i) {
                auto entry = utf8(r->Data.TXT.pStringArray[i]);
                if (entry == "version=1") version = true;
                if (entry.starts_with("id=")) item.installationId = entry.substr(3);
            }
        }
        if (!version || !validId(item.installationId) || item.installationId == self) continue;
        for (auto* r = srv.value; r; r = r->pNext) {
            if (r->wType != DNS_TYPE_SRV || !r->dwTtl) continue;
            item.host = utf8(r->Data.SRV.pNameTarget);
            item.port = r->Data.SRV.wPort;
            if (item.host.ends_with(".")) item.host.pop_back();
            if (!item.port || item.host.empty() || item.host.size() > 253 ||
                item.host.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != std::string::npos) continue;
            result.push_back(item);
            break;
        }
    }
    return result;
}
}
