#pragma once
#include "Json.h"
#include <array>
#include <string>

namespace tv {
// Shared by host setup and peer discovery. Never reassign another service's port.
inline constexpr std::array<int, 4> kServePorts{7443, 8443, 9443, 10443};
inline constexpr const char* kServeTarget = "http://127.0.0.1:17581";

inline std::string serveAuthority(const std::string& dns, int port) {
    return dns + ":" + std::to_string(port);
}
inline bool ownsServePort(JsonVal config, const std::string& dns, int port) {
    auto authority = serveAuthority(dns, port);
    auto tcp = config["TCP"][std::to_string(port)];
    auto handlers = config["Web"][authority]["Handlers"];
    return !config["AllowFunnel"][authority].boolean(false) &&
           tcp.boolean("HTTPS", false) && !tcp.contains("TCPForward") &&
           handlers.isObject() && handlers.size() == 1 &&
           handlers["/"].str("Proxy") == kServeTarget;
}
inline bool freeServePort(JsonVal config, const std::string& dns, int port) {
    if (config["TCP"].contains(std::to_string(port)) ||
        config["Web"].contains(serveAuthority(dns, port)) ||
        config["AllowFunnel"][serveAuthority(dns, port)].boolean(false)) return false;
    bool free = true;
    config["Foreground"].forEachObject([&](std::string_view, JsonVal session) {
        if (!freeServePort(session, dns, port)) free = false;
    });
    return free;
}
inline int existingServePort(JsonVal config, const std::string& dns) {
    for (int port : kServePorts)
        if (ownsServePort(config, dns, port)) return port;
    return 0;
}
// Only accept URLs for this peer and one of our known HTTPS ports.
inline int peerServePort(const std::string& dns, const std::string& url) {
    for (int port : kServePorts)
        if (url == "https://" + serveAuthority(dns, port)) return port;
    return url.empty() ? kServePorts.front() : 0;
}
} // namespace tv
