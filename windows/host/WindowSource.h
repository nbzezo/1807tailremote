#pragma once
#include "Desktop.h"
#include <dwmapi.h>
#include <algorithm>

namespace tv {
inline bool windowFrame(HWND window, RECT& frame) {
    DWORD cloaked = 0;
    return IsWindowVisible(window) && !IsIconic(window) &&
        SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && !cloaked &&
        SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame))) &&
        frame.right > frame.left + 1 && frame.bottom > frame.top + 1;
}

inline std::string windowId(HWND window) {
    DWORD pid = 0;
    DWORD thread = GetWindowThreadProcessId(window, &pid);
    return "win-" + std::to_string(pid) + "-" + std::to_string(thread) + "-" +
        std::to_string(reinterpret_cast<uintptr_t>(window));
}

inline void appendWindows(std::vector<Display>& outputs) {
    const auto monitors = outputs.size();
    if (!monitors) return;
    std::vector<HWND> windows;
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        reinterpret_cast<std::vector<HWND>*>(data)->push_back(window);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&windows));
    for (HWND window : windows) {
        RECT frame{};
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (pid == GetCurrentProcessId() || window == GetShellWindow() ||
            (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_NOACTIVATE) ||
            !windowFrame(window, frame)) continue;
        wchar_t title[512]{};
        int length = GetWindowTextW(window, title, 512);
        if (!length && !GetWindow(window, GW_OWNER)) continue;
        HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        for (size_t i = 0; i < monitors; ++i) {
            if (outputs[i].monitor != monitor) continue;
            Display item = outputs[i];
            item.id = windowId(window);
            item.window = window;
            item.primary = false;
            item.bounds = frame;
            item.name = length ? title : L"Dialog";
            outputs.push_back(std::move(item));
            break;
        }
    }
}
}
