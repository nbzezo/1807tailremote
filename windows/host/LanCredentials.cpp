#include "LanCredentials.h"
#include "SettingsStore.h"
#include <windows.h>
#include <wincrypt.h>
#include <algorithm>
namespace tv::lan {
uint64_t unixTimeMs() {
    FILETIME time; GetSystemTimeAsFileTime(&time); ULARGE_INTEGER ticks{}; ticks.LowPart = time.dwLowDateTime; ticks.HighPart = time.dwHighDateTime;
    return (ticks.QuadPart - 116444736000000000ull) / 10000;
}
namespace {
std::string protect(const std::string& plaintext) {
    DATA_BLOB input{static_cast<DWORD>(plaintext.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plaintext.data()))}, output{};
    if (!CryptProtectData(&input, L"TailRemote LAN permissions", nullptr, nullptr, nullptr,
        CRYPTPROTECT_LOCAL_MACHINE | CRYPTPROTECT_UI_FORBIDDEN, &output)) return {};
    DWORD size = 0; std::string encoded;
    if (CryptBinaryToStringA(output.pbData, output.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &size)) {
        encoded.resize(size);
        if (!CryptBinaryToStringA(output.pbData, output.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, encoded.data(), &size)) encoded.clear();
        else if (!encoded.empty() && encoded.back() == '\0') encoded.pop_back();
    }
    SecureZeroMemory(output.pbData, output.cbData); LocalFree(output.pbData); return encoded;
}
std::string unprotect(const std::string& encoded) {
    if (encoded.empty() || encoded.size() > 1024 * 1024) return {};
    DWORD size = 0;
    if (!CryptStringToBinaryA(encoded.data(), static_cast<DWORD>(encoded.size()), CRYPT_STRING_BASE64, nullptr, &size, nullptr, nullptr)) return {};
    std::vector<BYTE> encrypted(size);
    if (!CryptStringToBinaryA(encoded.data(), static_cast<DWORD>(encoded.size()), CRYPT_STRING_BASE64, encrypted.data(), &size, nullptr, nullptr)) return {};
    DATA_BLOB input{size, encrypted.data()}, output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) return {};
    std::string plaintext(reinterpret_cast<char*>(output.pbData), output.cbData);
    SecureZeroMemory(output.pbData, output.cbData); LocalFree(output.pbData); return plaintext;
}
bool valid(const Permission& item) {
    auto hex = [](const std::string& value, size_t size) { return value.size() == size && value.find_first_not_of("0123456789abcdef") == std::string::npos; };
    return hex(item.installationId, 32) && hex(item.credential, 64) && item.name.size() <= 128 &&
        (!item.outgoing || hex(item.fingerprint, 64));
}
}
CredentialVault::CredentialVault(Load load, Save save) : loader_(std::move(load)), saver_(std::move(save)) {
    if (!loader_) loader_ = [] { return settings::read().root().str("lanPermissionsProtected"); };
    if (!saver_) saver_ = [](const std::string& value) { return settings::update([&](MutJsonVal root) { root.set("lanPermissionsProtected", value); }); };
}
bool CredentialVault::load() {
    auto encoded = loader_();
    if (encoded.empty()) { permissions_.clear(); loaded_ = true; return true; }
    auto plaintext = unprotect(encoded); auto doc = JsonDoc::parse(plaintext);
    if (!plaintext.empty()) SecureZeroMemory(plaintext.data(), plaintext.size());
    if (!doc.isArray()) return false;
    std::vector<Permission> permissions;
    doc.root().forEachArray([&](JsonVal item) {
        Permission entry; entry.installationId = item.str("id"); entry.name = item.str("name"); entry.credential = item.str("credential");
        entry.fingerprint = item.str("fingerprint"); entry.outgoing = item.boolean("outgoing"); entry.autoConnect = item.boolean("autoConnect", true);
        entry.autoEnableSharing = item.boolean("autoEnableSharing"); entry.lastConnected = static_cast<uint64_t>(std::max<int64_t>(0, item.i64("lastConnected")));
        if (valid(entry) && permissions.size() < 128) permissions.push_back(std::move(entry));
    });
    permissions_ = std::move(permissions); loaded_ = true; return true;
}
bool CredentialVault::save(const std::vector<Permission>& permissions) {
    auto doc = MutJsonDoc::array();
    for (const auto& entry : permissions) doc.root().pushObj().set("id", entry.installationId).set("name", entry.name)
        .set("credential", entry.credential).set("fingerprint", entry.fingerprint).set("outgoing", entry.outgoing)
        .set("autoConnect", entry.autoConnect).set("autoEnableSharing", entry.autoEnableSharing).set("lastConnected", entry.lastConnected);
    auto plaintext = doc.dump(); auto encrypted = protect(plaintext); SecureZeroMemory(plaintext.data(), plaintext.size());
    return !encrypted.empty() && saver_(encrypted);
}
std::vector<Permission> CredentialVault::list() { std::lock_guard lock(mutex_); return load() ? permissions_ : std::vector<Permission>{}; }
bool CredentialVault::put(Permission permission) {
    if (!valid(permission)) return false;
    std::lock_guard lock(mutex_); if (!load()) return false;
    auto next = permissions_;
    auto existing = std::find_if(next.begin(), next.end(), [&](const auto& item) { return item.installationId == permission.installationId && item.outgoing == permission.outgoing; });
    if (existing != next.end()) *existing = std::move(permission);
    else { if (next.size() >= 128) return false; next.push_back(std::move(permission)); }
    if (!save(next)) return false; permissions_ = std::move(next); return true;
}
bool CredentialVault::revoke(const std::string& id, bool outgoing) {
    std::lock_guard lock(mutex_); if (!load()) return false;
    auto next = permissions_;
    std::erase_if(next, [&](const auto& item) { return item.installationId == id && item.outgoing == outgoing; });
    if (!save(next)) return false; permissions_ = std::move(next); return true;
}
bool CredentialVault::revokeAll() {
    std::lock_guard lock(mutex_); if (!save({})) return false;
    permissions_.clear(); loaded_ = true; return true;
}
}
