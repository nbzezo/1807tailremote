#include "PanelState.h"
#include "WinFs.h"
#include "HttpClient.h"
#include "LanClient.h"
#include "LanHost.h"
#include "DirectNetwork.h"

namespace panel_ui {
namespace {
std::vector<std::shared_ptr<tv::lan::ViewerProxy>> lanViewers;
void cacheLanWake(panel::Peer peer, std::shared_ptr<tv::lan::ViewerProxy> proxy) {
    std::thread([peer = std::move(peer), proxy = std::move(proxy)] {
        auto url = proxy->url(); URL_COMPONENTS parts{}; parts.dwStructSize = sizeof(parts);
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) return;
        panel::Internet session(WinHttpOpen(L"TailRemote", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0), WinHttpCloseHandle);
        if (!session) return;
        WinHttpSetTimeouts(session.get(), 2000, 2000, 2000, 3000);
        panel::Internet connection(WinHttpConnect(session.get(), L"127.0.0.1", parts.nPort, 0), WinHttpCloseHandle);
        if (!connection) return;
        auto doc = panel::request(connection.get(), L"/api/lan-private/wake");
        tv::TailnetPeer cached; cached.id = peer.id; cached.installationId = peer.installationId;
        cached.name = tv::i18n::toUtf8(peer.name); cached.dns = tv::i18n::toUtf8(peer.dns); cached.deviceType = peer.deviceType;
        doc.root().forEachArray([&](tv::JsonVal item) {
            auto mac = tv::wol::normalizeMac(item.str("mac")); uint32_t ip = 0;
            if (!mac || !tv::wol::parseIPv4(item.str("ip"), ip) || !tv::wol::isValidBroadcastIPv4(item.str("broadcast"))) return;
            cached.lan.push_back({"", *mac, item.str("ip"), item.str("broadcast"), item.str("subnet")});
        });
        if (!cached.lan.empty()) tv::wol::cacheOnlinePeers({cached});
    }).detach();
}
}
namespace { std::atomic_bool lanApprovalBusy{false}; }
void pollLanApproval() {
    if (lanApprovalBusy.exchange(true)) return;
    HWND owner = window;
    std::thread([owner] {
        auto pending = panel::lanLocalRequest(L"/api/lan/pending");
        auto prompt = std::make_unique<LanApprovalPrompt>();
        pending.root().forEachArray([&](tv::JsonVal item) {
            if (!prompt->id.empty()) return;
            prompt->id = item.str("requestId"); prompt->name = panel::wide(item.str("name"));
            prompt->source = panel::wide(item.str("source")); prompt->code = panel::wide(item.str("code"));
            prompt->remainingMs = item.i32("remainingMs");
        });
        if (!prompt->id.empty() && prompt->remainingMs > 0 && PostMessageW(owner, lanApprovalReady, 0, reinterpret_cast<LPARAM>(prompt.get())))
            prompt.release();
        else lanApprovalBusy = false;
    }).detach();
}
void showLanApproval(LanApprovalPrompt* raw) {
    std::unique_ptr<LanApprovalPrompt> prompt(raw);
    bool vi = tv::resolvedLanguage() == "vi";
    std::wstring content = prompt->name + L" (" + prompt->source + L")\n\n" +
        (vi ? L"Đối chiếu mã trên cả hai máy: " : L"Compare this code on both computers: ") + prompt->code + L"\n\n" +
        (vi ? L"Chấp nhận sẽ bật Share This PC cho toàn máy. Chia sẻ tiếp tục bật sau khi ngắt phiên; các máy khác có quyền hiện hành cũng có thể kết nối."
            : L"Accepting turns on Share This PC for the whole computer. Sharing stays on after disconnecting; other computers with existing permission may also connect.");
    TASKDIALOG_BUTTON buttons[] = {{IDYES, vi ? L"Chấp nhận" : L"Accept"}, {IDNO, vi ? L"Từ chối" : L"Reject"}};
    TASKDIALOGCONFIG config{}; config.cbSize = sizeof(config); config.hwndParent = window;
    config.dwFlags = TDF_CALLBACK_TIMER | TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.pszWindowTitle = L"TailRemote LAN";
    config.pszMainInstruction = vi ? L"Yêu cầu kết nối" : L"Connection request";
    config.pszContent = content.c_str(); config.cButtons = 2; config.pButtons = buttons; config.nDefaultButton = IDNO;
    config.pszVerificationText = vi ? L"Ghi nhớ máy này (không cho phép tự bật chia sẻ)" : L"Remember this computer (cannot turn on sharing automatically)";
    struct PromptTimer { const LanApprovalPrompt* prompt; WPARAM checked = 0; } timer{prompt.get()};
    config.lpCallbackData = reinterpret_cast<LONG_PTR>(&timer);
    config.pfCallback = [](HWND dialog, UINT notification, WPARAM elapsed, LPARAM, LONG_PTR data) -> HRESULT {
        auto& timer = *reinterpret_cast<PromptTimer*>(data);
        if (notification != TDN_TIMER) return S_OK;
        if (elapsed >= static_cast<WPARAM>(timer.prompt->remainingMs)) SendMessageW(dialog, TDM_CLICK_BUTTON, IDNO, 0);
        else if (elapsed >= timer.checked + 500) {
            timer.checked = elapsed; bool pending = false;
            auto requests = panel::lanLocalRequest(L"/api/lan/pending");
            requests.root().forEachArray([&](tv::JsonVal row) { if (row.str("requestId") == timer.prompt->id) pending = true; });
            if (!pending) SendMessageW(dialog, TDM_CLICK_BUTTON, IDNO, 0);
        }
        return S_OK;
    };
    int result = IDNO; BOOL remember = FALSE; TaskDialogIndirect(&config, &result, nullptr, &remember);
    auto decision = tv::MutJsonDoc::object(); decision.root().set("requestId", prompt->id).set("accept", result == IDYES).set("remember", remember != FALSE);
    std::thread([body = decision.dump(), remember = remember != FALSE && result == IDYES, vi, owner = window] {
        auto response = panel::lanLocalRequest(L"/api/lan/decision", body);
        if (remember && response && !response.root().boolean("remembered"))
            MessageBoxW(owner, vi ? L"Đã chấp nhận, nhưng không lưu được quyền kết nối." : L"Approved, but the connection permission could not be saved.", L"TailRemote", MB_ICONWARNING);
        lanApprovalBusy = false;
    }).detach();
}
namespace {
std::wstring toLowerCopy(std::wstring_view s) {
    std::wstring out(s);
    for (auto &ch : out)
        ch = towlower(ch);
    return out;
}

bool focusExistingPeerWindow(const std::wstring &peerName) {
    if (peerName.empty())
        return false;
    struct FindCtx {
        HWND self;
        std::wstring needle;
        HWND found = nullptr;
    } ctx{window, toLowerCopy(peerName), nullptr};

    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto *c = reinterpret_cast<FindCtx *>(lp);
            if (hwnd == c->self || !IsWindowVisible(hwnd))
                return TRUE;
            int len = GetWindowTextLengthW(hwnd);
            if (len <= 0)
                return TRUE;
            std::wstring title(size_t(len) + 1, L'\0');
            int got = GetWindowTextW(hwnd, title.data(), len + 1);
            if (got <= 0)
                return TRUE;
            title.resize(size_t(got));
            auto lower = toLowerCopy(title);
            const std::wstring prefix = c->needle + L" \u00B7 ";
            const std::wstring tightPrefix = c->needle + L" \u00B7";
            if (lower.find(L"tailremote") != std::wstring::npos &&
                (lower.rfind(prefix, 0) == 0 || lower.rfind(tightPrefix, 0) == 0)) {
                c->found = hwnd;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));

    if (!ctx.found)
        return false;
    if (IsIconic(ctx.found))
        ShowWindow(ctx.found, SW_RESTORE);
    SetForegroundWindow(ctx.found);
    return true;
}
std::wstring findInstalledChrome() {
    static constexpr wchar_t kAppPaths[] =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\chrome.exe";
    const HKEY kRoots[] = {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
    for (HKEY root : kRoots) {
        wchar_t buf[MAX_PATH]{};
        DWORD sz = sizeof(buf);
        if (RegGetValueW(root, kAppPaths, nullptr, RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS &&
            buf[0] != L'\0') {
            std::wstring path(buf);
            if (path.size() >= 2 && path.front() == L'"' && path.back() == L'"')
                path = path.substr(1, path.size() - 2);
            if (tv::fs::exists(path))
                return path;
        }
    }
    const KNOWNFOLDERID kFolders[] = {
        FOLDERID_ProgramFiles,
        FOLDERID_ProgramFilesX86,
        FOLDERID_LocalAppData,
    };
    for (const auto &folderId : kFolders) {
        PWSTR folder = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(folderId, 0, nullptr, &folder)) && folder) {
            auto candidate = tv::fs::join(folder, L"Google\\Chrome\\Application\\chrome.exe");
            CoTaskMemFree(folder);
            if (tv::fs::exists(candidate))
                return candidate;
        }
    }
    return {};
}
} // namespace
LRESULT CALLBACK hoverProc(HWND w, UINT msg, WPARAM a, LPARAM b, UINT_PTR subclassId, DWORD_PTR) {
    if (msg == WM_ERASEBKGND)
        return 1;
    if (msg == WM_MOUSEMOVE && hotButton != w) {
        auto old = hotButton;
        hotButton = w;
        if (old)
            InvalidateRect(old, nullptr, FALSE);
        TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, w, 0};
        TrackMouseEvent(&track);
        InvalidateRect(w, nullptr, FALSE);
    }
    if ((msg == WM_MOUSELEAVE || msg == WM_NCDESTROY) && hotButton == w) {
        hotButton = nullptr;
        if (msg == WM_MOUSELEAVE)
            InvalidateRect(w, nullptr, FALSE);
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(w, hoverProc, subclassId);
    }
    return DefSubclassProc(w, msg, a, b);
}

void refresh() {
    if (busy || IsIconic(window))
        return;
    busy = true;
    auto change = pending;
    pending.reset();
    HWND owner = window;
    std::thread([owner, change] {
        auto result = std::make_unique<Snapshot>(fetch(change));
        if (PostMessageW(owner, fetched, change.has_value(), (LPARAM)result.get()))
            result.release();
    }).detach();
}

std::wstring currentDirectShareUrl() {
    if (model.directAddresses.empty())
        return {};
    int idx = std::clamp(directAddrIndex, 0, int(model.directAddresses.size()) - 1);
    const auto &a = model.directAddresses[idx];
    return a.shareUrl.empty() ? a.url : a.shareUrl;
}

void copyTextToClipboard(const std::wstring &text, UINT timerId, UINT durationMs) {
    if (text.empty())
        return;
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    auto mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        if (auto p = GlobalLock(mem)) {
            memcpy(p, text.c_str(), bytes);
            GlobalUnlock(mem);
            if (OpenClipboard(window)) {
                bool ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, mem);
                CloseClipboard();
                if (ok) {
                    if (timerId == 2)
                        tsCopied = true;
                    if (timerId == 4)
                        directCopied = true;
                    if (timerId == 12)
                        tsAiCopied = true;
                    if (timerId == 13)
                        dirAiCopied = true;
                    if (timerId) {
                        SetTimer(window, timerId, durationMs, nullptr);
                        render();
                    }
                    return;
                }
            }
        }
        GlobalFree(mem);
    }
    MessageBoxW(window, T(tv::i18n::Key::ErrClipboardBusy).c_str(), T(tv::i18n::Key::AppTitle).c_str(),
                MB_ICONINFORMATION);
}

static std::wstring redactTokens(const std::wstring &input) {
    std::wstring out;
    out.reserve(input.size());
    auto isWord = [](wchar_t c) {
        return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_';
    };
    auto isDelim = [](wchar_t c) {
        return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == L'&' || c == L'\'' || c == L'"' ||
               c == L'`' || c == L',' || c == L';' || c == L')' || c == L']';
    };
    const size_t n = input.size();
    for (size_t i = 0; i < n;) {
        bool boundary = (i == 0) || !isWord(input[i - 1]);
        if (boundary && i + 6 <= n &&
            (input[i] == L't' || input[i] == L'T') &&
            (input[i + 1] == L'o' || input[i + 1] == L'O') &&
            (input[i + 2] == L'k' || input[i + 2] == L'K') &&
            (input[i + 3] == L'e' || input[i + 3] == L'E') &&
            (input[i + 4] == L'n' || input[i + 4] == L'N') &&
            input[i + 5] == L'=') {
            out += L"token=<redacted>";
            i += 6;
            while (i < n && !isDelim(input[i])) ++i;
            continue;
        }
        out.push_back(input[i++]);
    }
    return out;
}

void copyAiPrompt(const std::wstring &context, const std::wstring &rawError, const std::wstring &status,
                  UINT timerId) {
    const bool isZh = (appliedLanguage == "zh-Hans" || appliedLanguage == "zh-Hant");
    const std::wstring ver = tv::i18n::toWide(
        model.updateCurrent.empty() ? tv::updater::currentVersion() : model.updateCurrent);
    const std::wstring cleanCtx = redactTokens(context);
    const std::wstring cleanErr = redactTokens(rawError);
    const std::wstring cleanStatus = redactTokens(status);
    std::wstring prompt;
    if (isZh) {
        prompt = L"参考 https://tailremote.com/SKILL.md 排查以下问题：\r\n"
                 L"平台: Windows\r\n"
                 L"版本: " + ver + L"\r\n"
                 L"场景: " + cleanCtx + L"\r\n"
                 L"错误: " + cleanErr + L"\r\n"
                 L"状态: " + cleanStatus;
    } else {
        prompt = L"Troubleshoot this issue using https://tailremote.com/SKILL.md:\r\n"
                 L"Platform: Windows\r\n"
                 L"Version: " + ver + L"\r\n"
                 L"Context: " + cleanCtx + L"\r\n"
                 L"Error: " + cleanErr + L"\r\n"
                 L"Status: " + cleanStatus;
    }
    copyTextToClipboard(prompt, timerId, 2000);
}

void copy() { copyTextToClipboard(model.url, 2); }

void pumpDirectToggleQueue() {
    if (directToggleInFlight || !desiredDirectEnabled.has_value())
        return;
    bool target = *desiredDirectEnabled;
    desiredDirectEnabled.reset();
    directToggleInFlight = true;
    HWND owner = window;
    std::thread([owner, target] {
        auto doc = tv::MutJsonDoc::object();
        doc.root().set("enabled", target);
        auto err = updateDirect(doc.dump());
        auto *ptr = err ? new std::wstring(*err) : nullptr;
        if (!PostMessageW(owner, directToggleStepDone, target ? 1 : 0, (LPARAM)ptr))
            delete ptr;
    }).detach();
}

void toggleDirectOptimistic(bool next) {
    model.directEnabled = next;
    model.directError.clear();
    desiredDirectEnabled = next;
    if (!next && portWindow)
        DestroyWindow(portWindow);
    render();
    pumpDirectToggleQueue();
}

void sendDirectAction(std::string payload) {
    HWND owner = window;
    std::thread([owner, payload = std::move(payload)] {
        auto err = updateDirect(payload);
        auto *ptr = err ? new std::wstring(*err) : nullptr;
        if (!PostMessageW(owner, directDone, 0, (LPARAM)ptr))
            delete ptr;
    }).detach();
}


void beginDiscovery(bool background) {
    if (discovering || IsIconic(window))
        return;
    discovering = true;
    const bool progressive = peers.empty();
    auto owner = window;
    std::thread([owner, progressive] {
        size_t seen = 0;
        for (int iter = 0; iter < 32; ++iter) {
            if (!IsWindow(owner)) return;
            auto res = discover(progressive, seen);
            if (!res) {
                auto payload = std::make_unique<std::optional<std::vector<Peer>>>(std::nullopt);
                if (PostMessageW(owner, discovered, 1, (LPARAM)payload.get()))
                    payload.release();
                return;
            }
            const bool done = !progressive || res->complete;
            seen = res->peers.size();
            auto payload = std::make_unique<std::optional<std::vector<Peer>>>(std::move(res->peers));
            if (PostMessageW(owner, discovered, done ? 1 : 0, (LPARAM)payload.get()))
                payload.release();
            if (done) return;
        }
        auto fallback = std::make_unique<std::optional<std::vector<Peer>>>(std::nullopt);
        if (PostMessageW(owner, discovered, 1, (LPARAM)fallback.get()))
            fallback.release();
    }).detach();
}

void showPeers(std::optional<std::vector<Peer>> &result, bool complete) {
    if (!complete) {
        if (!result || result->size() <= peers.size())
            return;
        stalePeers = false;
        peers = std::move(*result);
        render(true);
        return;
    }
    const bool prevStale = stalePeers;
    stalePeers = !result;
    bool changed = (stalePeers != prevStale);
    if (result && *result != peers) {
        changed = true;
        std::wstring dns = (focused >= FirstPeer && size_t(focused - FirstPeer) < peers.size())
            ? peers[focused - FirstPeer].dns
            : L"";
        peers = std::move(*result);
        if (focused >= FirstPeer) {
            auto peer = std::find_if(peers.begin(), peers.end(), [&](const Peer &p) { return p.dns == dns; });
            focused = peer == peers.end() ? Login : FirstPeer + int(peer - peers.begin());
        }
        if (hovered >= FirstPeer) hovered = 0;
        if (pressedControl >= FirstPeer) pressedControl = 0;
        pressedPeerRelay = -1;
        pressedPeerName = -1;
    }
    render(changed);
}

bool openUrl(const std::wstring &url, bool appMode) {
    if (appMode) {
        if (auto chrome = findInstalledChrome(); !chrome.empty()) {
            const std::wstring arg = L"--app=" + url;
            if ((INT_PTR)ShellExecuteW(window, L"open", chrome.c_str(), arg.c_str(), nullptr, SW_SHOWNORMAL) > 32)
                return true;
        }
    }
    wchar_t browser[MAX_PATH]{};
    DWORD len = ARRAYSIZE(browser);
    if (SUCCEEDED(AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_EXECUTABLE, L"https", nullptr, browser, &len)) &&
        len > 0 && tv::fs::exists(browser)) {
        auto fname = tv::fs::filename(browser);
        for (auto &ch : fname)
            ch = towlower(ch);
        if (fname.size() > 4 && fname.compare(fname.size() - 4, 4, L".exe") == 0 &&
            fname != L"openwith.exe" && fname != L"launchwinapp.exe" && fname != L"rundll32.exe") {
            const bool isChromium = (fname == L"msedge.exe" || fname == L"chrome.exe" || fname == L"brave.exe");
            const std::wstring arg = (appMode && isChromium) ? (L"--app=" + url) : (L"\"" + url + L"\"");
            if ((INT_PTR)ShellExecuteW(window, L"open", browser, arg.c_str(), nullptr, SW_SHOWNORMAL) > 32)
                return true;
        }
    }
    return (INT_PTR)ShellExecuteW(window, nullptr, url.c_str(), nullptr, nullptr, SW_SHOWNORMAL) > 32;
}

void connectLanPeer(panel::Peer peer) {
    {
        tv::lan::Endpoint endpoint;
        bool vi = tv::resolvedLanguage() == "vi";
        if (!tv::lan::parseEndpoint(peer.lanUrl, endpoint)) return;
        endpoint.installationId = peer.installationId;
        // Probe first; subsequent requests pin this certificate before writing.
        auto device = tv::lan::requestJson(endpoint, "/api/lan/device");
        if (device.status != 200 || device.body.root().str("installationId") != peer.installationId) {
            MessageBoxW(window, vi ? L"Không xác minh được máy LAN." : L"Could not verify the LAN device.", L"TailRemote", MB_ICONWARNING); return;
        }
        std::string nonce = tv::generateDirectToken().substr(0, 32);
        tv::lan::CredentialVault vault;
        for (auto saved : vault.list()) {
            if (!saved.outgoing || !saved.autoConnect || saved.installationId != peer.installationId || saved.fingerprint != device.fingerprint) continue;
            auto resume = tv::MutJsonDoc::object();
            resume.root().set("installationId", tv::lan::installationId()).set("credential", saved.credential).set("nonce", nonce);
            auto granted = tv::lan::requestJson(endpoint, "/api/lan/resume", resume.dump(), saved.fingerprint);
            if (granted.status == 200 && !granted.body.root().str("credential").empty()) {
                saved.lastConnected = tv::lan::unixTimeMs(); vault.put(saved);
                auto proxy = std::make_shared<tv::lan::ViewerProxy>(endpoint, saved.fingerprint, granted.body.root().str("credential"), device.body.root().str("tailscaleUrl"));
                if (proxy->start() && openUrl(proxy->url(), true)) { cacheLanWake(peer, proxy); lanViewers.push_back(std::move(proxy)); }
                return;
            }
            if (granted.status != 401 && granted.status != 409) {
                MessageBoxW(window, vi ? L"Kết nối đã lưu không khả dụng." : L"The remembered connection is unavailable.", L"TailRemote", MB_ICONWARNING); return;
            }
            break;
        }
        auto body = tv::MutJsonDoc::object();
        body.root().set("name", tv::deviceName()).set("installationId", tv::lan::installationId()).set("nonce", nonce);
        auto started = tv::lan::requestJson(endpoint, "/api/lan/request", body.dump(), device.fingerprint);
        auto requestId = started.body.root().str("requestId");
        if (started.status != 202 || requestId.empty()) {
            MessageBoxW(window, vi ? L"Máy kia không nhận yêu cầu hoặc đã giới hạn yêu cầu." : L"The other computer is not accepting requests or has rate limited this request.", L"TailRemote", MB_ICONWARNING); return;
        }
        struct Waiting {
            std::atomic_bool cancelled{false}; std::atomic_int state{0}; std::string credential, rememberCredential;
        };
        auto waiting = std::make_shared<Waiting>();
        auto poll = tv::MutJsonDoc::object(); poll.root().set("requestId", requestId).set("nonce", nonce);
        std::string pollBody = poll.dump();
        std::thread worker([waiting, endpoint, pin = device.fingerprint, pollBody] {
            auto deadline = GetTickCount64() + 30000;
            while (!waiting->cancelled && GetTickCount64() < deadline) {
                auto result = tv::lan::requestJson(endpoint, "/api/lan/poll", pollBody, pin);
                auto state = result.body.root().str("state");
                if (result.status != 200 || (state != "pending" && state != "accepted")) { waiting->state = 2; break; }
                if (state == "accepted") {
                    waiting->credential = result.body.root().str("credential");
                    waiting->rememberCredential = result.body.root().str("rememberCredential");
                    waiting->state = waiting->credential.empty() ? 2 : 1; return;
                }
                Sleep(400);
            }
            tv::lan::requestJson(endpoint, "/api/lan/cancel", pollBody, pin);
            waiting->state = 2;
        });
        auto code = panel::wide(tv::lan::comparisonCode(device.fingerprint, nonce, requestId));
        std::wstring content = peer.name + L"\n\n" + (vi ? L"Đối chiếu mã trên cả hai máy: " : L"Compare this code on both computers: ") + code;
        TASKDIALOG_BUTTON buttons[] = {{IDCANCEL, vi ? L"Hủy" : L"Cancel"}, {IDOK, vi ? L"Kết nối" : L"Connect"}};
        TASKDIALOGCONFIG config{}; config.cbSize = sizeof(config); config.hwndParent = window;
        config.pszWindowTitle = L"TailRemote LAN"; config.pszMainInstruction = vi ? L"Đang chờ chấp nhận" : L"Waiting for approval";
        config.pszContent = content.c_str(); config.dwFlags = TDF_CALLBACK_TIMER | TDF_ALLOW_DIALOG_CANCELLATION;
        config.cButtons = 2; config.pButtons = buttons; config.nDefaultButton = IDCANCEL;
        config.lpCallbackData = reinterpret_cast<LONG_PTR>(waiting.get());
        config.pfCallback = [](HWND dialog, UINT notification, WPARAM elapsed, LPARAM, LONG_PTR data) -> HRESULT {
            auto* waiting = reinterpret_cast<Waiting*>(data);
            if (notification == TDN_CREATED) SendMessageW(dialog, TDM_ENABLE_BUTTON, IDOK, FALSE);
            if (notification == TDN_TIMER) {
                if (waiting->state == 1) { SendMessageW(dialog, TDM_ENABLE_BUTTON, IDOK, TRUE); SendMessageW(dialog, TDM_CLICK_BUTTON, IDOK, 0); }
                else if (waiting->state == 2 || elapsed >= 30000) SendMessageW(dialog, TDM_CLICK_BUTTON, IDCANCEL, 0);
            }
            return S_OK;
        };
        int result = IDCANCEL; TaskDialogIndirect(&config, &result, nullptr, nullptr);
        waiting->cancelled = result != IDOK;
        worker.join();
        if (result != IDOK || waiting->state != 1) {
            tv::lan::requestJson(endpoint, "/api/lan/cancel", pollBody, device.fingerprint); return;
        }
        auto proxy = std::make_shared<tv::lan::ViewerProxy>(endpoint, device.fingerprint, waiting->credential, device.body.root().str("tailscaleUrl"));
        if (!waiting->rememberCredential.empty()) {
            tv::lan::Permission permission; permission.installationId = peer.installationId; permission.name = tv::i18n::toUtf8(peer.name);
            permission.credential = waiting->rememberCredential; permission.fingerprint = device.fingerprint; permission.outgoing = true;
            permission.lastConnected = tv::lan::unixTimeMs();
            if (!vault.put(permission)) MessageBoxW(window, vi ? L"Đã chấp nhận, nhưng không lưu được quyền kết nối." : L"Approved, but the connection permission could not be saved.", L"TailRemote", MB_ICONWARNING);
        }
        if (proxy->start() && openUrl(proxy->url(), true)) {
            if (!waiting->rememberCredential.empty()) cacheLanWake(peer, proxy);
            lanViewers.push_back(std::move(proxy));
        }
        return;
    }
}
void connectPeer(size_t i) {
    if (i >= peers.size()) return;
    if (!peers[i].lanUrl.empty()) { connectLanPeer(peers[i]); return; }
    const ULONGLONG now = GetTickCount64();
    if (isPeerConnecting(peers[i].dns))
        return;
    auto armCooldown = [&](ULONGLONG ms) {
        connectingPeers[peers[i].dns] = GetTickCount64() + ms;
        ULONGLONG nextExpiry = 0;
        const ULONGLONG cur = GetTickCount64();
        for (const auto &kv : connectingPeers) {
            if (kv.second > cur && (nextExpiry == 0 || kv.second < nextExpiry))
                nextExpiry = kv.second;
        }
        if (nextExpiry > cur)
            SetTimer(window, 9, UINT(nextExpiry - cur + 50), nullptr);
        invalidateControl(FirstPeer + int(i));
    };
    if (focusExistingPeerWindow(peers[i].name)) {
        armCooldown(600);
        return;
    }
    auto url = peers[i].url;
    if (openUrl(url, /*appMode=*/true)) {
        armCooldown(3000);
    } else {
        MessageBoxW(window, T(tv::i18n::Key::ErrOpenBrowser).c_str(), T(tv::i18n::Key::AppTitle).c_str(),
                    MB_ICONWARNING);
    }
}

void wakePeerAt(size_t i) {
    if (i >= peers.size()) return;
    const auto &peer = peers[i];
    if (peer.available || !peer.canWake) return;
    const std::wstring key = peerFeedbackKey(peer);
    if (wakingPeers.count(key)) return;
    wakingPeers[key] = true;
    peerWakeFeedback.erase(key);
    invalidateControl(FirstPeer + int(i));

    const std::string peerQuery = !peer.id.empty() ? peer.id : (!peer.dns.empty() ? utf8(peer.dns) : peer.mac);
    HWND owner = window;
    std::string lang = model.language;
    std::thread([owner, key, peerQuery, lang] {
        auto res = panel::wakePeer(peerQuery);
        auto payload = std::make_unique<WakeDonePayload>();
        payload->key = key;
        payload->ok = res.ok;
        if (res.ok) {
            auto host = res.via.empty()
                ? tv::i18n::tr(lang, tv::i18n::Key::ThisPc)
                : tv::i18n::toWide(res.via);
            payload->text = tv::i18n::format(tv::i18n::tr(lang, tv::i18n::Key::DeviceWakeSentViaFmt), L"{host}", host);
        } else {
            const bool noRelay = res.error.find("no online TailRemote peer") != std::string::npos
                || res.error.find("Not on ") != std::string::npos;
            payload->text = tv::i18n::tr(lang, noRelay ? tv::i18n::Key::DeviceWakeNoRelay : tv::i18n::Key::DeviceWakeFailed);
        }
        if (!PostMessageW(owner, wakeDone, 0, reinterpret_cast<LPARAM>(payload.get()))) {
            return;
        }
        payload.release();
    }).detach();
}

void activate(int id) {
    if (id == LanSettings) { showLanSettings(); return; }
    if (!id || !controls[id].visible || !controls[id].enabled) return;
    if (id >= FirstPeer) {
        size_t idx = size_t(id - FirstPeer);
        if (idx < peers.size() && !peers[idx].available) {
            wakePeerAt(idx);
        } else {
            connectPeer(idx);
        }
        return;
    }
    switch (id) {
    case RemoteUnlock: {
        bool enable = !model.remoteUnlock;
        serviceBusy = true;
        render();
        HWND owner = window;
        std::thread([owner, enable] {
            wchar_t selfPath[MAX_PATH]{};
            GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
            auto hostExe = tv::fs::join(tv::fs::parentPath(selfPath), L"TailRemote.exe");
            SHELLEXECUTEINFOW sei{sizeof sei};
            sei.fMask = SEE_MASK_NOCLOSEPROCESS;
            sei.hwnd = owner;
            sei.lpVerb = L"runas";
            sei.lpFile = hostExe.c_str();
            sei.lpParameters = enable ? L"--install-service" : L"--uninstall-service";
            sei.nShow = SW_HIDE;
            DWORD err = 0;
            if (!ShellExecuteExW(&sei)) {
                err = GetLastError();
            } else if (sei.hProcess) {
                WaitForSingleObject(sei.hProcess, 15000);
                DWORD code = 1;
                if (GetExitCodeProcess(sei.hProcess, &code) && code != 0)
                    err = code;
                CloseHandle(sei.hProcess);
            }
            PostMessageW(owner, serviceDone, enable ? 1 : 0, LPARAM(err));
        }).detach();
        return;
    }
    case WinMinBtn: {
        ShowWindow(window, SW_MINIMIZE);
        return;
    }
    case WinCloseBtn: {
        PostMessageW(window, WM_CLOSE, 0, 0);
        return;
    }
    case TsOpenConsole: {
        const bool missing = model.url.empty() && model.networkError == L"Install Tailscale for Windows";
        if (tailscaleInstallBusy) return;
        if (missing) {
            tailscaleInstallBusy = true;
            tailscaleInstallLabel = tv::i18n::Key::UpdateDownloading;
            render(true);
            HWND owner = window;
            std::thread([owner] {
                std::wstring directory, installer;
                std::string error;
                auto install = [&]() -> bool {
                    wchar_t temp[MAX_PATH]{}, guidText[40]{};
                    GUID guid{};
                    DWORD length = GetTempPathW(MAX_PATH, temp);
                    if (!length || length >= MAX_PATH || FAILED(CoCreateGuid(&guid)) ||
                        !StringFromGUID2(guid, guidText, 40)) {
                        error = "Could not create a temporary installer folder.";
                        return false;
                    }
                    directory = tv::fs::join(temp, std::wstring(L"TailRemote-Tailscale-") + guidText);
                    if (!CreateDirectoryW(directory.c_str(), nullptr)) {
                        directory.clear();
                        error = "Could not create a temporary installer folder.";
                        return false;
                    }
                    installer = tv::fs::join(directory, L"tailscale-setup.exe");
                    if (!tv::http::downloadFile(
                            L"https://pkgs.tailscale.com/stable/tailscale-setup-latest.exe",
                            installer, error, L"TailRemote-Tailscale/1.0")) return false;
                    PostMessageW(owner, tailscaleInstallStage, 1, 0);
                    if (!tv::updater::isAuthenticodeSigned(installer)) {
                        error = "The Tailscale installer signature could not be verified.";
                        return false;
                    }
                    PostMessageW(owner, tailscaleInstallStage, 2, 0);
                    SHELLEXECUTEINFOW sei{sizeof sei};
                    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
                    sei.hwnd = owner;
                    sei.lpVerb = L"runas";
                    sei.lpFile = installer.c_str();
                    sei.nShow = SW_SHOWNORMAL;
                    if (!ShellExecuteExW(&sei)) {
                        if (GetLastError() != ERROR_CANCELLED)
                            error = "Could not start the Tailscale installer (" + std::to_string(GetLastError()) + ").";
                        return false;
                    }
                    if (!sei.hProcess) {
                        error = "Could not track the Tailscale installer.";
                        return false;
                    }
                    DWORD wait = WaitForSingleObject(sei.hProcess, INFINITE);
                    DWORD code = 1;
                    bool exited = wait == WAIT_OBJECT_0 && GetExitCodeProcess(sei.hProcess, &code);
                    CloseHandle(sei.hProcess);
                    if (!exited || (code != 0 && code != ERROR_SUCCESS_REBOOT_REQUIRED && code != ERROR_CANCELLED)) {
                        error = "Tailscale installation failed (" + std::to_string(code) + ").";
                        return false;
                    }
                    return true;
                };
                install();
                if (!installer.empty()) DeleteFileW(installer.c_str());
                if (!directory.empty()) RemoveDirectoryW(directory.c_str());
                auto result = std::make_unique<std::wstring>(tv::i18n::toWide(error));
                if (PostMessageW(owner, tailscaleInstallDone, 0, reinterpret_cast<LPARAM>(result.get())))
                    result.release();
            }).detach();
            return;
        }
        if (!openUrl(L"https://login.tailscale.com/admin/dns")) {
            MessageBoxW(window, T(tv::i18n::Key::ErrOpenBrowser).c_str(), T(tv::i18n::Key::AppTitle).c_str(),
                        MB_ICONWARNING);
        }
        return;
    }
    case TsCopyAiBtn: {
        if (!model.networkError.empty()) {
            std::wstring st = L"reachable=" + std::wstring(model.reachable ? L"true" : L"false") +
                              L", directEnabled=" + std::wstring(model.directEnabled ? L"true" : L"false") +
                              L", directPort=" + std::to_wstring(model.directPort);
            copyAiPrompt(L"Tailscale host setup", model.networkError, st, 12);
        }
        return;
    }
    case DirCopyAiBtn: {
        if (!model.directError.empty()) {
            std::wstring st = L"enabled=" + std::wstring(model.directEnabled ? L"true" : L"false") +
                              L", port=" + std::to_wstring(model.directPort) +
                              L", interfaces=" + std::to_wstring(model.directAddresses.size());
            copyAiPrompt(L"Direct Network (port " + std::to_wstring(model.directPort) + L")",
                         model.directError, st, 13);
        }
        return;
    }
    case FooterVersion: {
        const bool isInFlight = dialogs.updateApplyBusy || model.updateState == "downloading" ||
                                model.updateState == "verifying" || model.updateState == "installing";
        if (isInFlight) return;
        if (model.updateState == "available" || model.updateState == "error") {
            startUpdateInstall();
        } else {
            startUpdateCheck(true);
        }
        return;
    }
    case TabTailscale:
    case TabDirect: {
        ShareTab next = id == TabDirect ? ShareTab::Direct : ShareTab::Tailscale;
        if (shareTab != next) {
            shareTab = next;
            saveShareTab(shareTab);
            if (portWindow)
                DestroyWindow(portWindow);
            render();
        }
        return;
    }
    case DirToggle: {
        toggleDirectOptimistic(!model.directEnabled);
        return;
    }
    case DirPortPill: {
        openPortPopover();
        return;
    }
    case DirAddrCombo: {
        std::vector<PopupMenuItem> items;
        for (size_t i = 0; i < model.directAddresses.size(); ++i) {
            items.push_back({UINT(3000 + i), model.directAddresses[i].label, int(i) == directAddrIndex, false});
        }
        RECT r = controlScreenRect(DirAddrCombo);
        UINT choice = showPopupMenu(window, r.left, r.bottom + px(4), items);
        if (!window || !IsWindow(window))
            return;
        if (choice >= 3000 && choice < 3000 + model.directAddresses.size()) {
            directAddrIndex = int(choice - 3000);
            render();
        }
        return;
    }
    case DirCopyBtn: {
        copyTextToClipboard(currentDirectShareUrl(), 4);
        return;
    }
    case DirResetBtn: {
        auto doc = tv::MutJsonDoc::object();
        doc.root().set("rotateToken", true);
        sendDirectAction(doc.dump());
        return;
    }
    case Login: {
        pending = !model.login;
        settingsBusy = true;
        render();
        refresh();
        return;
    }
    case Copy: copy(); return;
    }
}

} // namespace panel_ui
