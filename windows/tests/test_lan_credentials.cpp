#include "LanCredentials.h"
#include <cstdio>
#include <cstdlib>
static void check(bool ok, const char* text) { if (!ok) { std::fprintf(stderr, "%s\n", text); std::exit(1); } }
int main() {
    std::string disk;
    auto load = [&] { return disk; }; auto save = [&](const std::string& value) { disk = value; return true; };
    tv::lan::CredentialVault vault(load, save);
    tv::lan::Permission permission; permission.installationId = std::string(32, 'a'); permission.name = "A";
    permission.credential = std::string(64, 'b'); permission.fingerprint = std::string(64, 'c'); permission.outgoing = true;
    check(vault.put(permission), "DPAPI protect and persist credential");
    check(disk.find(permission.credential) == std::string::npos && disk.find("credential") == std::string::npos, "serialized vault contains no plaintext credential");
    tv::lan::CredentialVault restarted(load, save);
    auto loaded = restarted.list();
    check(loaded.size() == 1 && loaded[0].credential == permission.credential && loaded[0].fingerprint == permission.fingerprint, "DPAPI restore after reopening vault");
    permission.autoEnableSharing = true; check(restarted.put(permission), "persist permission change");
    check(vault.list().size() == 1 && vault.list()[0].autoEnableSharing, "reload external vault updates");
    check(vault.revoke(permission.installationId, true) && restarted.list().empty(), "revocation removes persisted credential");
    check(vault.put(permission), "restore test record");
    disk[disk.size() / 2] = disk[disk.size() / 2] == 'A' ? 'B' : 'A';
    check(restarted.list().empty(), "corrupt DPAPI blob grants no permissions");
    check(restarted.revokeAll() && restarted.list().empty(), "revoke all recovers a corrupt vault safely");
    tv::lan::CredentialVault failing([] { return std::string(); }, [](const std::string&) { return false; });
    check(!failing.put(permission) && failing.list().empty(), "failed persistence grants no remembered permission");
    std::puts("LAN DPAPI credential vault tests passed");
}
