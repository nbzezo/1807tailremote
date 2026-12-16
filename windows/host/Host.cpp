#include <winsock2.h>
#include "Host.h"
#include "LanDiscovery.h"
#include "LanHost.h"
#include "SettingsStore.h"
#include "UpdateSchedule.h"
#include "WindowSource.h"
#include "HostInternal.h"
#include "DisplayModes.h"
#include "Firewall.h"
#include "Service.h"
#include "VirtualDisplay.h"
#include "WinFs.h"
#include <iphlpapi.h>
#include <tlhelp32.h>
#include <winsvc.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <limits>
#include <objbase.h>
#include <roapi.h>
#include <thread>
#include <vector>

namespace tv {
namespace host_detail {
void reply(Res& res, const MutJsonDoc& body, int status) {
    res.status = status;
    res.set_content(body.dump(), "application/json");
}
void replyError(Res& res, std::string_view msg, int status) {
    auto doc = MutJsonDoc::object();
    doc.root().set("error", msg);
    reply(res, doc, status);
}
JsonDoc parseBody(const std::string& text) {
    return JsonDoc::parse(text);
}
static std::string trim(std::string s) {
    auto start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return {};
    return s.substr(start, s.find_last_not_of(" \t\r\n") - start + 1);
}
static std::string toLowerCopy(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string peerIP(const Req& req) {
    auto chain = req.get_header_value("X-Forwarded-For");
    auto pos = chain.find_last_of(',');
    if (pos != std::string::npos) chain.erase(0, pos + 1);
    return trim(chain);
}
std::string directPeerIP(const Req& req) {
    return req.remote_addr.empty() ? "unknown" : req.remote_addr;
}
bool isDirectCookieValid(const Req& req, const std::string& token) {
    if (req.hostPaused && req.hostPaused->load()) return false;
    if (req.lanGrantActive) return req.lanGrantActive->load();
    if (token.empty() || !req.has_header("Cookie")) return false;
    std::string header = req.get_header_value("Cookie");
    size_t pos = 0;
    while (pos <= header.size()) {
        size_t semi = header.find(';', pos);
        std::string part = trim(header.substr(pos, semi == std::string::npos ? std::string::npos : semi - pos));
        auto eq = part.find('=');
        if (eq != std::string::npos && part.substr(0, eq) == "tr_direct") {
            return constantTimeEqual(part.substr(eq + 1), token);
        }
        if (semi == std::string::npos) break;
        pos = semi + 1;
    }
    return false;
}
} // namespace host_detail
using namespace host_detail;
namespace {
using AuthFailureMap = tv::FlatMap<std::string, std::vector<std::chrono::steady_clock::time_point>>;
constexpr size_t kMaxTrackedAuthPeers = 256;
constexpr auto kAuthFailureWindow = std::chrono::seconds(60);
// Failure list for `peer`, pruned to the last minute. When a new address arrives and the table
// is full, expired entries go first, then the address whose last failure is oldest, so a flood
// of distinct source addresses cannot grow the table (or its linear lookups) without bound.
std::vector<std::chrono::steady_clock::time_point>& authFailuresFor(AuthFailureMap& map, const std::string& peer,
                                                                    std::chrono::steady_clock::time_point now) {
    const auto expired = [&](const auto& t) { return now - t >= kAuthFailureWindow; };
    if (!map.contains(peer) && map.size() >= kMaxTrackedAuthPeers) {
        for (auto it = map.begin(); it != map.end();) {
            std::erase_if(it->second, expired);
            if (it->second.empty()) it = map.erase(it);
            else ++it;
        }
        if (map.size() >= kMaxTrackedAuthPeers) {
            auto oldest = map.begin();
            for (auto it = map.begin(); it != map.end(); ++it) {
                if (it->second.back() < oldest->second.back()) oldest = it;
            }
            map.erase(oldest);
        }
    }
    auto& list = map[peer];
    std::erase_if(list, expired);
    return list;
}
void replyAuthError(Res& res, std::string_view msg, int status) {
    auto doc = MutJsonDoc::object();
    doc.root().set("error", msg).set("authRequired", true);
    reply(res, doc, status);
}
bool originMatches(const std::string& actual, const std::string& expected) {
    return !actual.empty() && toLowerCopy(actual) == toLowerCopy(expected);
}
std::string makeDirectCookie(const std::string& token, bool secure) {
    std::string c = "tr_direct=" + token + "; HttpOnly; SameSite=Strict; Path=/";
    if (secure) c += "; Secure";
    return c;
}
bool isLoopbackPeerSystemTailscaled(int clientPort, int serverPort) {
    if (clientPort <= 0 || clientPort > 65535 || serverPort <= 0 || serverPort > 65535) return false;
    ULONG size = 0;
    if (GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS, 0) !=
            ERROR_INSUFFICIENT_BUFFER ||
        size == 0) {
        return false;
    }
    std::vector<BYTE> buf(size);
    if (GetExtendedTcpTable(buf.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS, 0) != NO_ERROR) {
        return false;
    }
    const auto* table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buf.data());
    const DWORD loopbackNet = htonl(INADDR_LOOPBACK);
    const u_short clientPortNet = htons(static_cast<u_short>(clientPort));
    const u_short serverPortNet = htons(static_cast<u_short>(serverPort));
    DWORD peerPid = 0;
    for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        const auto& row = table->table[i];
        if (row.dwLocalAddr == loopbackNet && row.dwRemoteAddr == loopbackNet &&
            static_cast<u_short>(row.dwLocalPort) == clientPortNet &&
            static_cast<u_short>(row.dwRemotePort) == serverPortNet) {
            peerPid = row.dwOwningPid;
            break;
        }
    }
    if (peerPid == 0) return false;

    // Query SCM for the running Tailscale service PID first.
    DWORD servicePid = 0;
    if (SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)) {
        if (SC_HANDLE svc = OpenServiceW(scm, L"Tailscale", SERVICE_QUERY_STATUS)) {
            SERVICE_STATUS_PROCESS ssp{};
            DWORD needed = 0;
            if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp),
                                     sizeof(ssp), &needed) &&
                ssp.dwCurrentState == SERVICE_RUNNING && ssp.dwProcessId != 0) {
                servicePid = ssp.dwProcessId;
            }
            CloseServiceHandle(svc);
        }
        CloseServiceHandle(scm);
    }
    if (servicePid != 0 && servicePid == peerPid) return true;

    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, peerPid);
    if (!proc) {
        // Match LocalSystem tailscaled.exe child workers of the SCM service PID.
        if (GetLastError() != ERROR_ACCESS_DENIED || servicePid == 0) return false;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return false;
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        bool matchedSubproc = false;
        if (Process32FirstW(snap, &pe)) {
            do {
                if (pe.th32ProcessID == peerPid) {
                    matchedSubproc = (pe.th32ParentProcessID == servicePid &&
                                      _wcsicmp(pe.szExeFile, L"tailscaled.exe") == 0);
                    break;
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
        return matchedSubproc;
    }
    wchar_t imgBuf[MAX_PATH]{};
    DWORD imgLen = ARRAYSIZE(imgBuf);
    bool imageOk = false;
    if (QueryFullProcessImageNameW(proc, 0, imgBuf, &imgLen)) {
        auto imgName = fs::filename(std::wstring_view(imgBuf, imgLen));
        imageOk = (_wcsicmp(imgName.c_str(), L"tailscaled.exe") == 0);
    }
    bool isSystem = false;
    if (imageOk) {
        HANDLE tok = nullptr;
        if (OpenProcessToken(proc, TOKEN_QUERY, &tok)) {
            DWORD tokSize = 0;
            GetTokenInformation(tok, TokenUser, nullptr, 0, &tokSize);
            if (tokSize > 0) {
                std::vector<BYTE> tokBuf(tokSize);
                if (GetTokenInformation(tok, TokenUser, tokBuf.data(), tokSize, &tokSize)) {
                    const auto* user = reinterpret_cast<const TOKEN_USER*>(tokBuf.data());
                    isSystem = user->User.Sid && IsWellKnownSid(user->User.Sid, WinLocalSystemSid);
                }
            }
            CloseHandle(tok);
        }
    }
    CloseHandle(proc);
    return imageOk && isSystem;
}

bool checkBodyLimit(const Req& r, Res& res) {
    if (r.method == "GET" || r.method == "HEAD" || r.path == "/api/files/upload") return true;
    if (r.has_header("Transfer-Encoding") && !trim(r.get_header_value("Transfer-Encoding")).empty()) {
        replyError(res, "Chunked transfer encoding is not supported on this endpoint", 411);
        return false;
    }
    const size_t limit = r.path == "/api/clipboard" ? (4 * 1024 * 1024) : (512 * 1024);
    if (r.contentLength > limit) {
        replyError(res, "Request body too large", 413);
        return false;
    }
    return true;
}
}
bool serve(bool test, std::atomic_bool& quitting, void* fixtureWindow, const char* testOutput,
           const HostTestOptions* options, std::string* errOut) {
    if (!test) options = nullptr;
    const bool physicalModes = !test || testOutput;
    int port = options ? options->port : (test ? 17582 : 17581);
    std::string localHost = "127.0.0.1:" + std::to_string(port);
    auto web = options && !options->webDirOverride.empty() ? options->webDirOverride : fs::join(executableDirectory(), L"Web");
    if (!fs::exists(fs::join(web, L"index.html"))) {
        if (errOut) *errOut = "Missing Web assets";
        return false;
    }
    http::Server server;
    if (!server.wsaOk()) {
        if (errOut) *errOut = "Winsock initialization failed";
        return false;
    }
    std::mutex mutex;
    std::atomic_bool allConnectionsPaused{false};
    std::mutex directServerMutex;
    Tailnet net;
    DirectConfig directCfg = test ? DirectConfig{} : loadDirectConfig();
    if (!test && directCfg.enabled && directCfg.token.empty()) {
        directCfg.token = generateDirectToken();
        if (!directCfg.token.empty()) saveDirectConfig(directCfg);
    }
    std::string directError;
    std::string lastSessionError;
    uint64_t lastSessionErrorAtMs = 0;
    uint16_t boundDirectPort = 0;
    std::atomic_bool directBindPending{false};
    std::unique_ptr<http::Server> directServer;
    std::unique_ptr<lan::Host> lanHost;
    std::thread directThread;
    AuthFailureMap authFailures;
    Rtc rtc;
    Transfer transfer(options ? options->transferDirectory : std::wstring{});
    SessionMap sessions;
    auto refresh = [&] {
        bool wasConnected = false;
        {
            std::lock_guard lock(mutex);
            wasConnected = !net.authority.empty();
        }
        auto attempt = [&]() -> TailnetResult {
            TailnetResult r;
            if (test) {
                r.net.ip = "127.0.0.1";
                return r;
            }
            r = readTailnet();
            if (!r.ok()) return r;
            if (!configureServe(r.net, r.error, &r.errKind)) {
                if (r.errKind == TailnetErrKind::None) r.errKind = TailnetErrKind::Fatal;
            }
            return r;
        };
        TailnetResult res = attempt();
        if (!res.ok() && res.errKind == TailnetErrKind::Transient && wasConnected) {
            for (int i = 0; i < 10 && !quitting; ++i) Sleep(200);
            if (quitting) return;
            res = attempt();
        }
        Tailnet current = std::move(res.net);
        if (!res.ok()) {
            current.authority.clear();
            current.error = res.error;
        }
        std::lock_guard lock(mutex);
        net = std::move(current);
    };
    const std::function<std::vector<Display>()> available = [&] {
        auto outputs = displays();
        if (options && options->windowProcessId) {
            appendWindows(outputs);
            std::erase_if(outputs, [&](const Display& source) {
                DWORD pid = 0;
                if (source.window) GetWindowThreadProcessId(source.window, &pid);
                return pid != options->windowProcessId;
            });
            return outputs;
        }
        if (test && testOutput)
            std::erase_if(outputs,[&](const auto& d){return d.primary || d.id!=testOutput;});
        if (test && fixtureWindow) {
            auto window = static_cast<HWND>(fixtureWindow);
            auto monitor = MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
            std::erase_if(outputs,[&](auto& d) {
                HMONITOR m = d.monitor;
                if (!m && d.output) { DXGI_OUTPUT_DESC info{}; d.output->GetDesc(&info); m = info.Monitor; }
                return m != monitor;
            });
            if (!outputs.empty()) {
                auto& d=outputs.front();
                d.id="fixture"; d.primary=true; d.window=window;
                GetClientRect(window,&d.bounds);
            }
        }
        return outputs;
    };
    auto restoreModes = [&] {
        bool complete=true;
        for (auto& d : available()) if (!modes::restore(d)) complete=false;
        return complete;
    };
    using Clock = std::chrono::steady_clock;
    std::optional<Clock::time_point> idleSince;
    bool restorePending=physicalModes;
    const std::function<bool(const Req&)> local = [&](const Req& r){ return r.get_header_value("Host") == localHost && !r.has_header("X-Forwarded-For"); };
    server.set_pre_routing_handler([&](const Req& r, Res& res) {
        r.hostPaused = &allConnectionsPaused;
        bool hostLocal = local(r);
        if (!hostLocal && allConnectionsPaused) {
            replyError(res, "Connections are paused", 403); return http::Server::HandlerResponse::Handled;
        }
        auto host = r.get_header_value("Host");
        bool allowed = hostLocal;
        if (!allowed && !test && !r.has_header("Tailscale-Funnel-Request")) {
            // Only trust Tailscale proxy headers / tailnet Host when the loopback peer is
            // the SYSTEM-privileged tailscaled.exe reverse proxy.
            if (isLoopbackPeerSystemTailscaled(r.remote_port, port)) {
                std::lock_guard lock(mutex);
                if (host == net.authority && !host.empty()) {
                    auto ip = peerIP(r);
                    if (!ip.empty()) {
                        if (std::find(net.selfIps.begin(), net.selfIps.end(), ip) != net.selfIps.end()) {
                            allowed = true;
                        } else {
                            for (const auto& p : net.peers)
                                if (std::find(p.ips.begin(), p.ips.end(), ip) != p.ips.end()) {allowed = true; break;}
                        }
                    }
                }
            }
        }
        if (!allowed || r.has_header("Tailscale-Funnel-Request") ||
            (r.method != "GET" && r.method != "HEAD" && r.get_header_value("Origin") != (hostLocal ? "http://" : "https://") + host)) {
            replyError(res, "Private same-origin connection required", 403);
            return http::Server::HandlerResponse::Handled;
        }
        if (!hostLocal && r.has_header("X-TailRemote-LAN-Grant") && (!lanHost || !lanHost->authorizeFallback(r))) {
            replyError(res, "LAN grant revoked or unavailable", 403); return http::Server::HandlerResponse::Handled;
        }
        if (!checkBodyLimit(r, res)) {
            return http::Server::HandlerResponse::Handled;
        }
        return http::Server::HandlerResponse::Unhandled;
    });
    updater::RemoteManager updaterMgr;
    updaterMgr.setOnStateChanged([&](const updater::RemoteSnapshot& snap) {
        if (quitting) return;
        auto msgDoc = MutJsonDoc::object();
        msgDoc.root().set("type", "host-update-state");
        host_detail::writeUpdateStatus(msgDoc.root().addObj("update"), snap);
        const std::string msg = msgDoc.dump();
        std::vector<std::shared_ptr<Session>> targets;
        {
            std::lock_guard lock(mutex);
            targets.reserve(sessions.size());
            for (const auto& [k, active] : sessions) targets.push_back(active.session);
        }
        for (const auto& s : targets) s->sendMessage(msg);
    });
    auto registerCommonRoutes = [&](http::Server& srv, bool isDirect) {
        host_detail::registerCommonRoutes(srv, isDirect, test, physicalModes, web, local, available,
                                          mutex, net, rtc, transfer, updaterMgr, sessions, directCfg,
                                          directError, lastSessionError, lastSessionErrorAtMs,
                                          restorePending, idleSince);
    };

    auto stopDirectServer = [&] {
        std::lock_guard dlock(directServerMutex);
        if (directServer) {
            directServer->stop();
        }
        if (directThread.joinable()) directThread.join();
        directServer.reset();
        boundDirectPort = 0;
    };

    auto applyDirectConfigLocked = [&](const DirectConfig& next, bool persist, std::string* applyErr = nullptr) -> bool {
        if (!next.enabled) {
            if (persist && !saveDirectConfig(next, applyErr)) return false;
            if (directServer) directServer->stop();
            if (directThread.joinable()) directThread.join();
            directServer.reset();
            boundDirectPort = 0;
            directBindPending.store(false, std::memory_order_release);
            std::lock_guard lock(mutex);
            directCfg = next;
            directError.clear();
            return true;
        }
        if (directServer && boundDirectPort == next.port) {
            if (persist && !saveDirectConfig(next, applyErr)) return false;
            directBindPending.store(false, std::memory_order_release);
            std::lock_guard lock(mutex);
            directCfg = next;
            directError.clear();
            return true;
        }

        auto srv = std::make_unique<http::Server>();
        if (!srv->wsaOk()) {
            std::string err = "Winsock initialization failed";
            if (applyErr) *applyErr = err;
            std::lock_guard lock(mutex);
            directError = err;
            return false;
        }
        srv->set_pre_routing_handler([&](const Req& r, Res& res) {
            r.hostPaused = &allConnectionsPaused;
            if (allConnectionsPaused) {
                replyError(res, "Connections are paused", 403); return http::Server::HandlerResponse::Handled;
            }
            DirectConfig cfgCopy;
            {
                std::lock_guard lock(mutex);
                cfgCopy = directCfg;
            }
            if (!cfgCopy.enabled || cfgCopy.token.empty()) {
                replyError(res, "Direct Network is disabled.", 403);
                return http::Server::HandlerResponse::Handled;
            }
            auto host = r.get_header_value("Host");
            if (r.has_header("Tailscale-Funnel-Request") || host.empty()) {
                replyError(res, "Direct connection required.", 403);
                return http::Server::HandlerResponse::Handled;
            }
            const bool isHTTPS = false;
            const std::string origin = "http://" + host;
            const std::string peer = directPeerIP(r);

            if (r.method == "GET" && !r.path.starts_with("/api/") && r.has_param("token")) {
                const auto now = Clock::now();
                const auto queryToken = r.get_param_value("token");
                int authOutcome = 0; // 0 = wrong, 1 = ok, 2 = rate limited
                std::string matchedToken;
                {
                    std::lock_guard lock(mutex);
                    auto& list = authFailuresFor(authFailures, peer, now);
                    if (list.size() >= 5) {
                        authOutcome = 2;
                    } else if (constantTimeEqual(queryToken, directCfg.token)) {
                        authFailures.erase(peer);
                        matchedToken = directCfg.token;
                        authOutcome = 1;
                    } else {
                        list.push_back(now);
                        authOutcome = 0;
                    }
                }
                if (authOutcome == 2) {
                    replyAuthError(res, "Too many failed attempts. Try again in a minute.", 429);
                    return http::Server::HandlerResponse::Handled;
                }
                if (authOutcome == 1) {
                    if (r.path == "/" || r.path == "/index.html" || r.path.starts_with("/display/")) {
                        res.set_header("Cache-Control", "no-store");
                        res.set_header("Set-Cookie", makeDirectCookie(matchedToken, isHTTPS));
                        res.set_header("Referrer-Policy", "no-referrer");
                        return http::Server::HandlerResponse::Unhandled;
                    }
                    std::string safeLoc = "/";
                    if (r.path.size() > 1 && r.path.starts_with("/") && !r.path.starts_with("//") &&
                        r.path.find('\\') == std::string::npos) {
                        safeLoc = r.path;
                    }
                    res.status = 302;
                    res.set_header("Location", safeLoc);
                    res.set_header("Cache-Control", "no-store");
                    res.set_header("Set-Cookie", makeDirectCookie(matchedToken, isHTTPS));
                    res.set_header("X-Frame-Options", "DENY");
                    res.set_content("", "text/plain");
                    return http::Server::HandlerResponse::Handled;
                }
            }

            if (r.path == "/api/auth" && r.method == "POST") {
                if (!originMatches(r.get_header_value("Origin"), origin)) {
                    replyError(res, "Open this action from TailRemote.", 403);
                    return http::Server::HandlerResponse::Handled;
                }
                if (!checkBodyLimit(r, res)) {
                    return http::Server::HandlerResponse::Handled;
                }
                return http::Server::HandlerResponse::Unhandled;
            }

            if (r.path == "/api/direct" || r.path == "/api/settings" || r.path == "/api/peers") {
                replyError(res, "Local access required.", 403);
                return http::Server::HandlerResponse::Handled;
            }

            if (r.path.starts_with("/api/")) {
                if (!isDirectCookieValid(r, cfgCopy.token)) {
                    replyAuthError(res, "Authentication required.", 401);
                    return http::Server::HandlerResponse::Handled;
                }
                if (r.method != "GET" && r.method != "HEAD") {
                    if (!originMatches(r.get_header_value("Origin"), origin)) {
                        replyError(res, "Open this action from TailRemote.", 403);
                        return http::Server::HandlerResponse::Handled;
                    }
                    if (!checkBodyLimit(r, res)) {
                        return http::Server::HandlerResponse::Handled;
                    }
                }
            }
            return http::Server::HandlerResponse::Unhandled;
        });

        srv->Post("/api/auth", [&](const Req& r, Res& res) {
            const auto now = Clock::now();
            const std::string peer = directPeerIP(r);
            auto bodyDoc = JsonDoc::parse(r.body);
            auto body = bodyDoc.root();
            const bool validBody = body.isObject() && body["token"].isString();
            std::string candidate = validBody ? trim(body.str("token")) : std::string{};
            int authOutcome = 0; // 0 = wrong, 1 = ok, 2 = rate limited, 3 = bad body
            std::string matchedToken;
            {
                std::lock_guard lock(mutex);
                auto& list = authFailuresFor(authFailures, peer, now);
                if (list.size() >= 5) {
                    authOutcome = 2;
                } else if (!validBody) {
                    if (list.empty()) authFailures.erase(peer);
                    authOutcome = 3;
                } else if (constantTimeEqual(candidate, directCfg.token)) {
                    authFailures.erase(peer);
                    matchedToken = directCfg.token;
                    authOutcome = 1;
                } else {
                    list.push_back(now);
                    authOutcome = 0;
                }
            }
            if (authOutcome == 2) {
                replyAuthError(res, "Too many failed attempts. Try again in a minute.", 429);
                return;
            }
            if (authOutcome == 3) {
                replyAuthError(res, "Enter the passcode to connect.", 400);
                return;
            }
            if (authOutcome == 0) {
                replyAuthError(res, "Incorrect passcode.", 401);
                return;
            }
            res.set_header("Set-Cookie", makeDirectCookie(matchedToken, false));
            auto okDoc = MutJsonDoc::object();
            okDoc.root().set("ok", true);
            reply(res, okDoc, 200);
        });

        registerCommonRoutes(*srv, true);

        if (!test && !options) ensureFirewallRules();
        if (!srv->bind_to_port(options ? "127.0.0.1" : "0.0.0.0", next.port)) {
            std::string err = "Could not bind Direct Network port " + std::to_string(next.port);
            if (applyErr) *applyErr = err;
            std::lock_guard lock(mutex);
            directError = err;
            return false;
        }
        // Persist configuration before stopping the previous listener.
        if (persist && !saveDirectConfig(next, applyErr)) {
            srv->stop();
            return false;
        }
        if (directServer) directServer->stop();
        if (directThread.joinable()) directThread.join();
        directServer.reset();
        boundDirectPort = 0;
        http::Server* raw = srv.get();
        std::thread nextThread([raw] { raw->listen_after_bind(); });
        {
            std::lock_guard lock(mutex);
            directCfg = next;
            directError.clear();
        }
        directServer = std::move(srv);
        boundDirectPort = next.port;
        directBindPending.store(false, std::memory_order_release);
        directThread = std::move(nextThread);
        return true;
    };

    struct ProgressiveDiscovery {
        std::mutex mu;
        std::condition_variable cv;
        bool running = false;
        bool finished = false;
        std::vector<TailnetPeer> partial;
        std::thread worker;
    } progDisc;
    auto joinProgDisc = [&] {
        std::thread toJoin;
        {
            std::lock_guard lock(progDisc.mu);
            progDisc.cv.notify_all();
            if (progDisc.worker.joinable()) toJoin = std::move(progDisc.worker);
        }
        if (toJoin.joinable()) toJoin.join();
    };

    registerCommonRoutes(server, false);
    server.Get("/api/lan/status", [&](const Req& r, Res& res) {
        if (!local(r)) return replyError(res, "Local settings required", 403);
        auto doc = MutJsonDoc::object(); auto out = doc.root();
        out.set("discovery", lan::discoveryEnabled()).set("port", lanHost ? lanHost->port() : 0)
            .set("receiving", lanHost && lanHost->approvals().receiving()).set("paused", allConnectionsPaused.load());
        auto blocked = out.addArr("blocked"); if (lanHost) for (const auto& id : lanHost->approvals().blocked()) blocked.push(id);
        auto history = out.addArr("history");
        if (lanHost) for (const auto& item : lanHost->approvals().history(GetTickCount64())) {
            bool active = false;
            { std::lock_guard lock(mutex); for (const auto& [id, session] : sessions) if (session.owner == "lan:" + item.id) active = true; }
            history.pushObj().set("name", item.name).set("source", item.peer).set("installationId", item.installationId)
                .set("state", lan::requestStateName(item.state)).set("active", active).set("ageMs", GetTickCount64() - item.created);
        }
        reply(res, doc);
    });
    server.Get("/api/lan/permissions", [&](const Req& r, Res& res) {
        if (!local(r)) return replyError(res, "Local settings required", 403);
        auto doc = MutJsonDoc::array();
        if (lanHost) for (const auto& permission : lanHost->permissions().list())
            doc.root().pushObj().set("installationId", permission.installationId).set("name", permission.name)
                .set("outgoing", permission.outgoing).set("autoConnect", permission.autoConnect)
                .set("autoEnableSharing", permission.autoEnableSharing).set("lastConnected", permission.lastConnected);
        reply(res, doc);
    });
    server.Post("/api/lan/permissions", [&](const Req& r, Res& res) {
        if (!local(r) || test || !lanHost) return replyError(res, "Local settings required", 403);
        auto doc = parseBody(r.body); auto body = doc.root();
        if (!doc.isObject()) return replyError(res, "Invalid permission update", 400);
        auto id = body.str("installationId"); bool outgoing = body.boolean("outgoing");
        bool saved = false;
        std::vector<std::string> revokedOwners;
        if (body.boolean("revokeAll")) {
            auto permissions = lanHost->permissions().list(); saved = lanHost->permissions().revokeAll();
            if (saved) for (const auto& item : permissions) {
                wol::forgetInstallation(item.installationId);
                auto owners = lanHost->approvals().revokeInstallation(item.installationId);
                revokedOwners.insert(revokedOwners.end(), owners.begin(), owners.end());
            }
        } else if (body.boolean("revoke")) {
            saved = lanHost->permissions().revoke(id, outgoing);
            if (saved) wol::forgetInstallation(id);
            if (saved) revokedOwners = lanHost->approvals().revokeInstallation(id);
        } else {
            for (auto permission : lanHost->permissions().list()) if (permission.installationId == id && permission.outgoing == outgoing) {
                if (body["name"].isString()) permission.name = body.str("name");
                if (body["autoConnect"].isBool()) permission.autoConnect = body.boolean("autoConnect");
                if (body["autoEnableSharing"].isBool()) permission.autoEnableSharing = body.boolean("autoEnableSharing");
                saved = lanHost->permissions().put(permission); break;
            }
        }
        if (!saved) return replyError(res, "Could not update saved permission", 500);
        std::vector<std::shared_ptr<Session>> revoked;
        { std::lock_guard lock(mutex);
            for (auto it = sessions.begin(); it != sessions.end();) {
                if (std::find(revokedOwners.begin(), revokedOwners.end(), it->second.owner) != revokedOwners.end()) {
                    revoked.push_back(std::move(it->second.session)); it = sessions.erase(it);
                } else ++it;
            }
        }
        auto out = MutJsonDoc::object(); out.root().set("ok", true); reply(res, out);
    });
    server.Get("/api/lan/pending", [&](const Req& r, Res& res) {
        if (!local(r)) return replyError(res, "Local settings required", 403);
        auto doc = MutJsonDoc::array();
        if (lanHost) for (const auto& item : lanHost->approvals().pending(GetTickCount64()))
            doc.root().pushObj().set("requestId", item.id).set("name", item.name).set("source", item.peer).set("code", item.code)
                .set("remainingMs", static_cast<int>(lan::ApprovalQueue::timeoutMs - std::min<uint64_t>(lan::ApprovalQueue::timeoutMs, GetTickCount64() - item.created)));
        reply(res, doc);
    });
    server.Post("/api/lan/decision", [&](const Req& r, Res& res) {
        if (!local(r) || test) return replyError(res, "Local settings required", 403);
        auto doc = parseBody(r.body);
        if (!doc.isObject() || !doc.root()["accept"].isBool()) return replyError(res, "Invalid decision", 400);
        bool remembered = false;
        if (!lanHost || !lanHost->decide(doc.root().str("requestId"), doc.root().boolean("accept"), doc.root().boolean("remember"), &remembered))
            return replyError(res, "Request expired, screen locked, or sharing could not be enabled", 409);
        auto out = MutJsonDoc::object(); out.root().set("ok", true).set("rememberAvailable", true).set("remembered", remembered); reply(res, out);
    });
    server.Post("/api/lan/settings", [&](const Req& r, Res& res) {
        if (!local(r) || test) return replyError(res, "Local settings required", 403);
        auto doc = parseBody(r.body); auto body = doc.root();
        if (!doc.isObject()) return replyError(res, "Invalid settings", 400);
        if (body["discovery"].isBool() && !lan::setDiscoveryEnabled(body.boolean("discovery")))
            return replyError(res, "Could not save discovery preference", 500);
        std::vector<std::shared_ptr<Session>> revoked;
        if (lanHost) {
            if (body["discovery"].isBool()) lanHost->refreshAdvertisement();
            if (body["receiving"].isBool()) lanHost->approvals().setReceiving(body.boolean("receiving"));
            if (body["paused"].isBool()) {
                bool paused = body.boolean("paused"); allConnectionsPaused = paused; lanHost->approvals().setPaused(paused);
                if (paused) {
                    std::lock_guard lock(mutex);
                    for (auto& [id, active] : sessions) revoked.push_back(std::move(active.session));
                    sessions.clear();
                }
            }
            auto block = body.str("block"); if (!block.empty()) lanHost->approvals().block(block);
            auto unblock = body.str("unblock"); if (!unblock.empty()) lanHost->approvals().unblock(unblock);
            auto disconnect = body.str("disconnect", block);
            if (!disconnect.empty()) {
                auto owners = lanHost->approvals().revokeInstallation(disconnect);
                std::lock_guard lock(mutex);
                for (auto it = sessions.begin(); it != sessions.end();) {
                    if (std::find(owners.begin(), owners.end(), it->second.owner) != owners.end()) { revoked.push_back(std::move(it->second.session)); it = sessions.erase(it); }
                    else ++it;
                }
            }
            if (body.boolean("disconnectAll")) {
                auto history = lanHost->approvals().history(GetTickCount64());
                for (const auto& item : history) lanHost->approvals().revokeInstallation(item.installationId);
                std::lock_guard lock(mutex);
                for (auto& [id, active] : sessions) revoked.push_back(std::move(active.session)); sessions.clear();
            }
            auto blocked = lanHost->approvals().blocked();
            if (!settings::update([&](MutJsonVal root) {
                if (body["receiving"].isBool()) root.set("lanReceiving", body.boolean("receiving"));
                if (body["paused"].isBool()) root.set("lanPaused", body.boolean("paused"));
                auto array = root.addArr("lanBlocked"); for (const auto& id : blocked) array.push(id);
            })) return replyError(res, "Could not persist LAN settings", 500);
        }
        auto out = MutJsonDoc::object(); out.root().set("ok", true); reply(res, out);
    });
    server.Get("/api/peers", [&](const Req& r, Res& res){
        if (!local(r)) return replyError(res, "Local settings required", 403);
        std::vector<TailnetPeer> peers;
        {std::lock_guard lock(mutex); if (!net.authority.empty()) peers = net.peers;}
        auto writePeers = [&](const std::vector<TailnetPeer>& list, bool complete) {
            auto outDoc = MutJsonDoc::array();
            lan::CredentialVault vault; auto aliases = vault.list();
            for (const auto& p : list) {
                std::string displayName = p.name;
                for (const auto& alias : aliases) if (alias.outgoing && alias.installationId == p.installationId && !alias.name.empty()) displayName = alias.name;
                auto row = outDoc.root().pushObj();
                row.set("id", p.id)
                   .set("name", displayName)
                   .set("dns", p.dns)
                   .set("os", p.os)
                   .set("url", p.url.empty() ? (p.dns.empty() ? std::string() : ("https://" + p.dns + ":7443")) : p.url)
                   .set("deviceType", p.deviceType.empty() ? "laptop" : p.deviceType)
                   .set("available", p.available)
                   .set("canWake", !p.lan.empty())
                   .set("viewing", p.viewing);
                row.set("installationId", p.installationId)
                   .set("lanUrl", p.lanUrl)
                   .set("tailscaleUrl", p.tailscaleUrl)
                   .set("sharing", p.sharing)
                   .set("acceptsRequests", p.acceptsRequests);
                row.set("trusted", p.trusted);
                if (!p.lan.empty()) {
                    row.set("mac", p.lan.front().mac)
                       .set("broadcast", p.lan.front().broadcast)
                       .set("subnet", p.lan.front().subnet);
                }
                if (p.latencyMs) row.set("latencyMs", *p.latencyMs);
                if (!p.networkPath.empty()) row.set("networkPath", p.networkPath);
                if (!p.lastSeen.empty()) row.set("lastSeen", p.lastSeen);
            }
            res.set_header("X-Discovery-Complete", complete ? "1" : "0");
            reply(res, outDoc);
        };
        const bool progressive = r.has_param("progressive") && r.get_param_value("progressive") == "1";
        if (!progressive) {
            auto found = availableDesktops(peers);
            return writePeers(found, true);
        }

        size_t seen = 0;
        if (r.has_param("seen")) {
            auto val = r.get_param_value("seen");
            uint64_t parsed = 0;
            auto [end, ec] = std::from_chars(val.data(), val.data() + val.size(), parsed);
            if (ec == std::errc{} && end == val.data() + val.size()) seen = static_cast<size_t>(parsed);
        }
        std::thread prevWorker;
        std::vector<TailnetPeer> snapshot;
        bool complete = true;
        {
            std::unique_lock lock(progDisc.mu);
            if (!progDisc.running && (!progDisc.finished || seen == 0)) {
                if (progDisc.worker.joinable()) prevWorker = std::move(progDisc.worker);
                progDisc.running = true;
                progDisc.finished = false;
                progDisc.partial.clear();
                progDisc.worker = std::thread([&progDisc, peers = std::move(peers)]() {
                    auto finalList = availableDesktops(peers, [&](const std::vector<TailnetPeer>& partial) {
                        std::lock_guard lk(progDisc.mu);
                        progDisc.partial = partial;
                        progDisc.cv.notify_all();
                    });
                    std::lock_guard lk(progDisc.mu);
                    progDisc.partial = std::move(finalList);
                    progDisc.running = false;
                    progDisc.finished = true;
                    progDisc.cv.notify_all();
                });
            }
            if (prevWorker.joinable()) {
                lock.unlock();
                prevWorker.join();
                lock.lock();
            }
            progDisc.cv.wait_for(lock, std::chrono::seconds(15), [&] {
                return quitting.load() || !progDisc.running || progDisc.partial.size() > seen;
            });
            snapshot = progDisc.partial;
            complete = !progDisc.running || quitting.load();
        }
        writePeers(snapshot, complete);
    });
    server.Post("/api/settings", [&](const Req& r,Res& res){
        if (!local(r) || test) return replyError(res, "Local settings required", 403);
        auto bodyDoc = parseBody(r.body);
        if (!bodyDoc) return replyError(res, "Invalid JSON body", 400);
        auto body = bodyDoc.root();
        std::string saveErr;
        if (!saveSettings(body, &saveErr)) {
            return replyError(res, saveErr.empty() ? "Could not save settings" : saveErr, 400);
        }
        auto outDoc = MutJsonDoc::object();
        outDoc.root().set("ok", true);
        reply(res, outDoc);
    });
    server.Post("/api/direct", [&](const Req& r, Res& res){
        if (!local(r) || (test && !options)) return replyError(res, "Local access required.", 403);
        auto bodyDoc = parseBody(r.body);
        if (!bodyDoc) return replyError(res, "Invalid JSON body", 400);
        auto body = bodyDoc.root();
        if (!body.isObject()) return replyError(res, "Expected a JSON object", 400);
        std::vector<std::shared_ptr<Session>> revoked;
        {
            std::lock_guard dlock(directServerMutex);
            DirectConfig prev;
            {
                std::lock_guard lock(mutex);
                prev = directCfg;
            }
            DirectConfig next = prev;
            if (body["enabled"].isBool())
                next.enabled = body.boolean("enabled");
            if (auto pv = body["port"]; !pv.isNull()) {
                if (!pv.isInt())
                    return replyError(res, "Direct port must be between 1024 and 65535 (excluding 7443 and 17581).", 400);
                int p = pv.i32();
                if (!isValidDirectPort(p))
                    return replyError(res, "Direct port must be between 1024 and 65535 (excluding 7443 and 17581).", 400);
                next.port = static_cast<uint16_t>(p);
            }
            if (body.boolean("rotateToken", false) || (next.enabled && next.token.empty())) {
                std::string tokErr;
                next.token = generateDirectToken(&tokErr);
                if (next.token.empty()) return replyError(res, tokErr.empty() ? "Failed to generate random token" : tokErr, 500);
            }
            const bool revokeDirect = (!next.enabled && prev.enabled) || (next.token != prev.token);
            std::string applyErr;
            if (!applyDirectConfigLocked(next, !test, &applyErr)) {
                return replyError(res, applyErr.empty() ? "Could not apply Direct Network settings" : applyErr, 500);
            }
            if (revokeDirect) {
                std::lock_guard lock(mutex);
                for (auto it = sessions.begin(); it != sessions.end(); ) {
                    if (it->second.direct) {
                        revoked.push_back(std::move(it->second.session));
                        it = sessions.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
            std::lock_guard lock(mutex);
            reply(res, directStatusDoc(directCfg, directError, true));
        }
        // Dropping `revoked` outside both locks closes Direct WebRTC sessions cleanly.
    });
    if (port == 0) port = server.bind_to_any_port("127.0.0.1");
    else if (!server.bind_to_port("127.0.0.1", port)) port = -1;
    if (port <= 0) {
        if (errOut) *errOut = "TailRemote port is already in use";
        return false;
    }
    localHost = "127.0.0.1:" + std::to_string(port);
    if (!test) {
        lanHost = std::make_unique<lan::Host>([&] {
            std::lock_guard lock(mutex); return directCfg.enabled;
        }, [&] {
            std::lock_guard dlock(directServerMutex);
            DirectConfig next;
            { std::lock_guard lock(mutex); next = directCfg; }
            next.enabled = true;
            if (next.token.empty()) next.token = generateDirectToken();
            return !next.token.empty() && applyDirectConfigLocked(next, true);
        }, [&](http::Server& srv) { registerCommonRoutes(srv, true); }, std::string(), [&] {
            std::lock_guard lock(mutex); return net.authority.empty() ? std::string() : "https://" + net.authority;
        });
        {
            auto saved = settings::read(); auto preferences = saved.root();
            lanHost->approvals().setReceiving(preferences.boolean("lanReceiving", true));
            allConnectionsPaused = preferences.boolean("lanPaused", false);
            lanHost->approvals().setPaused(allConnectionsPaused);
            preferences["lanBlocked"].forEachArray([&](JsonVal id) { if (id.isString()) lanHost->approvals().block(id.str()); });
        }
        uint16_t preferredLanPort;
        { std::lock_guard lock(mutex); preferredLanPort = directCfg.port == 7445 ? 0 : 7445; }
        if (!lanHost->start(true, "0.0.0.0", preferredLanPort)) lanHost.reset();
    }
    if (!test) {
        std::lock_guard dlock(directServerMutex);
        DirectConfig startup;
        { std::lock_guard lock(mutex); startup = directCfg; }
        if (startup.enabled && !applyDirectConfigLocked(startup, false)) {
            directBindPending.store(true, std::memory_order_release);
        }
    }
    rtc.startHevcProbe();
    if (test) refresh();
    std::jthread maintenance([&](std::stop_token stop){
        if (!test && !stop.stop_requested() && !quitting) refresh();
        unsigned ticks = 0;
        updater::UpdateSchedule updateSchedule;
        bool powerActive = false;
        EXECUTION_STATE powerState = ES_CONTINUOUS;
        bool waitingAwake = false;
        while (!stop.stop_requested() && !quitting) {
            Sleep(200);
            bool hasSessions = false;
            if (++ticks % 5 == 0) {
                std::vector<std::shared_ptr<Session>> expired;
                {
                    std::lock_guard lock(mutex);
                    for (const auto& [k, active] : sessions) {
                        auto d = active.session->diagnostics();
                        if (!d.error.empty()) {
                            lastSessionError = d.error;
                            lastSessionErrorAtMs = GetTickCount64();
                        } else if (d.connectedAtMs > lastSessionErrorAtMs) {
                            lastSessionError.clear();
                        }
                    }
                    for (auto it = sessions.begin(); it != sessions.end(); ) {
                        if (it->second.session->expired()) {
                            expired.push_back(std::move(it->second.session));
                            it = sessions.erase(it);
                        } else {
                            ++it;
                        }
                    }
                    hasSessions = !sessions.empty();
                    if (restorePending && sessions.empty()) {
                        auto now=Clock::now();
                        if (!idleSince) idleSince=now;
                        if (now-*idleSince >= std::chrono::seconds(3)) {
                            restorePending=!restoreModes();
                            idleSince=now;
                        }
                    }
                }
                // Dropping `expired` outside `mutex` tears down expired WebRTC sessions cleanly.
            } else {
                std::lock_guard lock(mutex);
                hasSessions = !sessions.empty();
            }
            if (hasSessions != powerActive) {
                powerActive = hasSessions;
                if (powerActive) {
                    transfer.syncSequence();
                }
            }
            // Read shared preferences once per second, including changes from the user tray
            // when this host runs in the SYSTEM service session.
            if (!test && (ticks == 1 || ticks % 5 == 0)) waitingAwake = keepAwake();
            const EXECUTION_STATE desiredPower = ES_CONTINUOUS
                | ((hasSessions || waitingAwake) ? ES_SYSTEM_REQUIRED : 0)
                | (hasSessions ? ES_DISPLAY_REQUIRED : 0);
            if (desiredPower != powerState) {
                // Retain the previous state on failure so the next tick retries.
                if (SetThreadExecutionState(desiredPower)) powerState = desiredPower;
            }
            if (!test && directBindPending.load(std::memory_order_acquire) && ticks % 10 == 0) {
                std::lock_guard dlock(directServerMutex);
                DirectConfig retryCfg;
                {
                    std::lock_guard lock(mutex);
                    retryCfg = directCfg;
                }
                if (!retryCfg.enabled) {
                    directBindPending.store(false, std::memory_order_release);
                } else if (!directServer || boundDirectPort != retryCfg.port) {
                    applyDirectConfigLocked(retryCfg, false);
                } else {
                    directBindPending.store(false, std::memory_order_release);
                }
            }
            if (!test && ticks == 75 && !rtc.hevcSupported()) {
                HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                rtc.ensureHevcSupported();
                if (SUCCEEDED(hrCom)) CoUninitialize();
            }
            if (!test && ticks >= 50 && ticks % 5 == 0) {
                SYSTEMTIME localTime{};
                GetLocalTime(&localTime);
                const uint32_t date = uint32_t(localTime.wYear) * 10000 + localTime.wMonth * 100 + localTime.wDay;
                if (updateSchedule.due(date, localTime.wHour))
                    updaterMgr.checkAsync(resolvedLanguage(), skippedUpdateVersion());
            }
            if (hasSessions && ticks % 2 == 0) {
                if (auto event = transfer.pollClipboard()) {
                    std::vector<std::shared_ptr<Session>> targets;
                    {
                        std::lock_guard lock(mutex);
                        targets.reserve(sessions.size());
                        for (const auto& [k, active] : sessions) targets.push_back(active.session);
                    }
                    for (const auto& s : targets) s->sendMessage(*event);
                }
            }
            if (ticks % 100 == 0) {
                const auto now = Clock::now();
                std::lock_guard lock(mutex);
                for (auto it = authFailures.begin(); it != authFailures.end();) {
                    std::erase_if(it->second, [&](const auto& t) { return now - t >= std::chrono::seconds(60); });
                    if (it->second.empty()) it = authFailures.erase(it);
                    else ++it;
                }
            }
            bool online = false;
            {
                std::lock_guard lock(mutex);
                online = !net.authority.empty();
            }
            if ((online && ticks % 100 == 0) || (!online && ticks % 40 == 0)) refresh();
        }
        if (powerState != ES_CONTINUOUS) SetThreadExecutionState(ES_CONTINUOUS);
        server.stop();
    });
    if (options && options->listening) options->listening(port);
    server.listen_after_bind();
    if (lanHost) lanHost->stop();
    stopDirectServer();
    maintenance.request_stop();
    maintenance.join();
    joinProgDisc();
    sessions.clear();
    if (physicalModes) restoreModes();
    return true;
}
}
