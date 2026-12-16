#include "PanelState.h"
#include "LanClient.h"
#include "LanCredentials.h"
namespace panel_ui {
namespace {
struct TextPrompt { HWND edit = nullptr; bool done = false, accepted = false; std::wstring value, label; };
LRESULT CALLBACK textPromptProc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* prompt = reinterpret_cast<TextPrompt*>(GetWindowLongPtrW(dialog, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        prompt = static_cast<TextPrompt*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
        SetWindowLongPtrW(dialog, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(prompt));
    }
    if (!prompt) return DefWindowProcW(dialog, message, wparam, lparam);
    if (message == WM_COMMAND && (LOWORD(wparam) == IDOK || LOWORD(wparam) == IDCANCEL)) {
        prompt->accepted = LOWORD(wparam) == IDOK;
        if (prompt->accepted) { wchar_t value[512]; GetWindowTextW(prompt->edit, value, 512); prompt->value = value; }
        prompt->done = true; return 0;
    }
    if (message == WM_CLOSE) { prompt->done = true; return 0; }
    return DefWindowProcW(dialog, message, wparam, lparam);
}
std::optional<std::wstring> promptText(const std::wstring& label, const std::wstring& initial = {}) {
    TextPrompt prompt; prompt.label = label; prompt.value = initial;
    WNDCLASSW cls{}; cls.hInstance = GetModuleHandleW(nullptr); cls.lpfnWndProc = textPromptProc;
    cls.lpszClassName = L"TailRemote.LanTextPrompt"; cls.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    RegisterClassW(&cls);
    RECT parent{}; GetWindowRect(window, &parent);
    HWND dialog = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, cls.lpszClassName, L"TailRemote LAN",
        WS_POPUP | WS_CAPTION | WS_SYSMENU, parent.left + 30, parent.top + 80, 440, 170, window, nullptr, cls.hInstance, &prompt);
    if (!dialog) return {};
    auto control = [&](const wchar_t* type, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id) {
        HWND item = CreateWindowExW(wcscmp(type, L"EDIT") == 0 ? WS_EX_CLIENTEDGE : 0, type, text,
            WS_CHILD | WS_VISIBLE | style, x, y, w, h, dialog, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), cls.hInstance, nullptr);
        SendMessageW(item, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE); return item;
    };
    control(L"STATIC", label.c_str(), 0, 14, 12, 406, 24, 0);
    prompt.edit = control(L"EDIT", initial.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, 14, 42, 406, 26, 100);
    SendMessageW(prompt.edit, EM_SETLIMITTEXT, 500, 0);
    control(L"BUTTON", L"OK", WS_TABSTOP | BS_DEFPUSHBUTTON, 244, 88, 80, 27, IDOK);
    control(L"BUTTON", tv::resolvedLanguage() == "vi" ? L"Hủy" : L"Cancel", WS_TABSTOP, 338, 88, 80, 27, IDCANCEL);
    EnableWindow(window, FALSE); ShowWindow(dialog, SW_SHOW); SetFocus(prompt.edit);
    MSG msg{};
    while (!prompt.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dialog, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    DestroyWindow(dialog); EnableWindow(window, TRUE); SetForegroundWindow(window);
    return prompt.accepted ? std::optional<std::wstring>(prompt.value) : std::nullopt;
}
int task(const std::wstring& instruction, const std::wstring& content, std::vector<TASKDIALOG_BUTTON>& buttons) {
    TASKDIALOGCONFIG config{}; config.cbSize = sizeof(config); config.hwndParent = window;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
    config.pszWindowTitle = L"TailRemote LAN"; config.pszMainInstruction = instruction.c_str(); config.pszContent = content.c_str();
    config.cButtons = static_cast<UINT>(buttons.size()); config.pButtons = buttons.data(); config.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    int result = IDCLOSE; TaskDialogIndirect(&config, &result, nullptr, nullptr); return result;
}
void manualConnect() {
    bool vi = tv::resolvedLanguage() == "vi";
    auto input = promptText(vi ? L"Địa chỉ IPv4 hoặc tên máy, kèm cổng nếu khác 7445" : L"IPv4 address or hostname, with port if different from 7445");
    if (!input || input->empty()) return;
    std::string value = tv::i18n::toUtf8(*input);
    if (value.find(':') == std::string::npos) value += ":7445";
    if (!value.starts_with("https://")) value = "https://" + value;
    tv::lan::Endpoint endpoint;
    if (!tv::lan::parseEndpoint(value, endpoint)) return;
    auto device = tv::lan::requestJson(endpoint, "/api/lan/device");
    auto id = device.body.root().str("installationId");
    if (device.status != 200 || device.body.root().str("service") != "tailremote" || id.size() != 32) {
        MessageBoxW(window, vi ? L"Không tìm thấy dịch vụ TailRemote LAN." : L"TailRemote LAN service was not found.", L"TailRemote", MB_ICONWARNING); return;
    }
    panel::Peer peer; peer.name = panel::wide(device.body.root().str("name", endpoint.host)); peer.dns = panel::wide(endpoint.host);
    peer.id = "lan:" + id; peer.installationId = id; peer.lanUrl = value; peer.url = panel::wide(value);
    connectLanPeer(std::move(peer));
}
}
void showLanSettings() {
    bool vi = tv::resolvedLanguage() == "vi";
    for (;;) {
        auto status = panel::lanLocalRequest(L"/api/lan/status");
        auto permissions = panel::lanLocalRequest(L"/api/lan/permissions");
        if (!status.isObject()) return;
        bool discovery = status.root().boolean("discovery"), receiving = status.root().boolean("receiving"), paused = status.root().boolean("paused");
        std::vector<std::wstring> labels{
            (vi ? L"Tìm máy LAN: " : L"LAN discovery: ") + std::wstring(discovery ? L"ON" : L"OFF"),
            (vi ? L"Nhận yêu cầu: " : L"Receive requests: ") + std::wstring(receiving ? L"ON" : L"OFF"),
            paused ? (vi ? L"Tiếp tục kết nối" : L"Resume connections") : (vi ? L"Tạm ngừng mọi kết nối" : L"Pause all connections"),
            vi ? L"Kết nối bằng địa chỉ IP…" : L"Connect using an IP address…",
            vi ? L"Ngắt tất cả phiên" : L"Disconnect all sessions",
            vi ? L"Lịch sử và máy đang điều khiển" : L"History and active controllers",
            vi ? L"Thu hồi mọi quyền đã lưu" : L"Revoke all remembered permissions"};
        std::vector<tv::JsonVal> rows;
        permissions.root().forEachArray([&](tv::JsonVal row) { rows.push_back(row); labels.push_back(panel::wide(row.str("name", row.str("installationId")))); });
        std::vector<std::string> blocked;
        status.root()["blocked"].forEachArray([&](tv::JsonVal id) { blocked.push_back(id.str()); labels.push_back((vi ? L"Bỏ chặn: " : L"Unblock: ") + panel::wide(id.str())); });
        std::vector<TASKDIALOG_BUTTON> buttons; for (size_t i = 0; i < labels.size(); ++i) buttons.push_back({100 + static_cast<int>(i), labels[i].c_str()});
        int result = task(vi ? L"Cài đặt LAN" : L"LAN settings", (vi ? L"Cổng LAN: " : L"LAN port: ") + std::to_wstring(status.root().i32("port")), buttons);
        if (result == IDCLOSE || result == IDCANCEL) return;
        auto update = tv::MutJsonDoc::object(); const wchar_t* path = L"/api/lan/settings";
        if (result == 100) update.root().set("discovery", !discovery);
        else if (result == 101) update.root().set("receiving", !receiving);
        else if (result == 102) update.root().set("paused", !paused);
        else if (result == 103) { manualConnect(); return; }
        else if (result == 104) update.root().set("disconnectAll", true);
        else if (result == 105) {
            std::wstring history;
            status.root()["history"].forEachArray([&](tv::JsonVal row) {
                history += panel::wide(row.str("name")) + L" (" + panel::wide(row.str("source")) + L") — " + panel::wide(row.str("state"));
                if (row.boolean("active")) history += vi ? L" — đang điều khiển" : L" — controlling now";
                history += L"\n";
            });
            MessageBoxW(window, history.empty() ? (vi ? L"Chưa có lịch sử trong lần chạy này." : L"No history in this run.") : history.c_str(), L"TailRemote LAN", MB_OK); continue;
        } else if (result == 106) { path = L"/api/lan/permissions"; update.root().set("revokeAll", true); }
        else if (result >= 107 && static_cast<size_t>(result - 107) < rows.size()) {
            auto row = rows[result - 107];
            std::vector<TASKDIALOG_BUTTON> actions{{200, vi ? L"Đổi tên…" : L"Rename…"}, {201, vi ? L"Đổi quyền tự kết nối" : L"Toggle automatic connection"},
                {202, vi ? L"Đổi quyền tự bật chia sẻ" : L"Toggle permission to turn on sharing"}, {203, vi ? L"Ngắt phiên" : L"Disconnect"},
                {204, vi ? L"Thu hồi" : L"Revoke"}, {205, vi ? L"Chặn" : L"Block"}};
            int action = task(panel::wide(row.str("name")), (vi ? L"Tự kết nối / tự bật chia sẻ: " : L"Auto connect / enable sharing: ") +
                std::wstring(row.boolean("autoConnect") ? L"ON" : L"OFF") + L" / " + (row.boolean("autoEnableSharing") ? L"ON" : L"OFF") +
                (vi ? L"\nLần kết nối cuối: " : L"\nLast connection: ") +
                std::to_wstring(row.i64("lastConnected") > 0 ? (tv::lan::unixTimeMs() - static_cast<uint64_t>(row.i64("lastConnected"))) / 60000 : 0) +
                (vi ? L" phút trước" : L" minutes ago") + L"\nID: " + panel::wide(row.str("installationId")), actions);
            auto id = row.str("installationId"); path = L"/api/lan/permissions";
            update.root().set("installationId", id).set("outgoing", row.boolean("outgoing"));
            if (action == 200) { auto name = promptText(vi ? L"Tên máy" : L"Device name", panel::wide(row.str("name"))); if (!name) continue; update.root().set("name", tv::i18n::toUtf8(*name)); }
            else if (action == 201) update.root().set("autoConnect", !row.boolean("autoConnect"));
            else if (action == 202) update.root().set("autoEnableSharing", !row.boolean("autoEnableSharing"));
            else if (action == 203 || action == 205) { path = L"/api/lan/settings"; update.root().set(action == 203 ? "disconnect" : "block", id); }
            else if (action == 204) update.root().set("revoke", true);
            else continue;
        } else {
            size_t index = static_cast<size_t>(result - 107) - rows.size();
            if (index >= blocked.size()) continue; update.root().set("unblock", blocked[index]);
        }
        if (!panel::lanLocalRequest(path, update.dump())) MessageBoxW(window, vi ? L"Không cập nhật được cài đặt LAN." : L"LAN settings could not be updated.", L"TailRemote", MB_ICONWARNING);
    }
}
}
