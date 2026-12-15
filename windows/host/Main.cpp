#include "WgcTrayBridge.h"
#include "Cli.h"
#include "Host.h"
#include "I18n.h"
#include "Service.h"
#include "Tailnet.h"
#include "Updater.h"
#include "VirtualDisplay.h"
#include "WinFs.h"
#include <windows.h>
#include <shellapi.h>
#include <roapi.h>
#include <thread>
#include <vector>

namespace tv {
int runPanel(HINSTANCE instance, std::wstring_view cmdLine, int show);
}
namespace installer {
int runInstaller(HINSTANCE instance, int show);
}

namespace {
std::atomic_bool quitting = false;
NOTIFYICONDATAW icon{sizeof(icon)};
constexpr UINT tray = WM_APP + 1;
UINT taskbarCreatedMsg = 0;

bool isServiceHostRunning() {
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, L"Global\\TailRemote.Host");
    if (m) {
        CloseHandle(m);
        return true;
    }
    return GetLastError() == ERROR_ACCESS_DENIED;
}

void waitForServiceHost(DWORD timeoutMs) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while (!quitting && !isServiceHostRunning() && GetTickCount64() < deadline) {
        Sleep(100);
    }
}

void panel(const wchar_t* params = nullptr);

void closeExistingTrayAndWait(DWORD timeoutMs) {
    HWND existing = FindWindowW(L"TailRemoteHost", nullptr);
    if (!existing) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(existing, &pid);
    HANDLE proc = (pid && pid != GetCurrentProcessId()) ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    PostMessageW(existing, WM_CLOSE, 0, 0);
    if (proc) {
        WaitForSingleObject(proc, timeoutMs);
        CloseHandle(proc);
    } else {
        const ULONGLONG deadline = GetTickCount64() + timeoutMs;
        while (IsWindow(existing) && GetTickCount64() < deadline) Sleep(50);
    }
}

HANDLE acquireTrayMutexWithHandoff(bool serviceMode, bool openPanelOnExisting) {
    HANDLE traySingle = CreateMutexW(nullptr, FALSE, L"Local\\TailRemote.Tray");
    if (!traySingle) return nullptr;
    if (GetLastError() != ERROR_ALREADY_EXISTS) return traySingle;

    // Wait for an existing Local\TailRemote.Tray mutex to clear during mode transitions.
    bool shouldReplace = !serviceMode;
    if (serviceMode) {
        if (HANDLE oldHost = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\TailRemote.Host")) {
            CloseHandle(oldHost);
            shouldReplace = true;
        }
    }
    if (!shouldReplace) {
        if (openPanelOnExisting) {
            if (serviceMode) waitForServiceHost(2000);
            panel();
        }
        CloseHandle(traySingle);
        return nullptr;
    }

    CloseHandle(traySingle);
    closeExistingTrayAndWait(5000);
    const ULONGLONG deadline = GetTickCount64() + 5000;
    while (GetTickCount64() < deadline) {
        traySingle = CreateMutexW(nullptr, FALSE, L"Local\\TailRemote.Tray");
        if (!traySingle) return nullptr;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return traySingle;
        CloseHandle(traySingle);
        Sleep(100);
    }
    return nullptr;
}

void panel(const wchar_t* params) {
    auto app = tv::fs::join(tv::executableDirectory(), L"TailRemote.exe");
    std::wstring fullParams = L"--panel";
    if (params && *params) {
        fullParams += L" ";
        fullParams += params;
    }
    ShellExecuteW(nullptr, L"open", app.c_str(), fullParams.c_str(), nullptr, SW_SHOWNORMAL);
}

LRESULT CALLBACK messages(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (taskbarCreatedMsg && msg == taskbarCreatedMsg) {
        Shell_NotifyIconW(NIM_ADD, &icon);
        return 0;
    }
    if (msg == tray && l == WM_LBUTTONUP) { panel(); return 0; }
    if (msg == tray && l == WM_RBUTTONUP) {
        const std::string pref = tv::languagePreference();
        const std::string lang = tv::i18n::resolveLanguage(pref);
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, tv::i18n::tr(lang, tv::i18n::Key::TrayOpen).c_str());
        if (tv::updater::updatesEnabled())
            AppendMenuW(menu, MF_STRING, 3, tv::i18n::tr(lang, tv::i18n::Key::TrayCheckUpdates).c_str());
        AppendMenuW(menu, MF_STRING | (tv::keepAwake() ? MF_CHECKED : MF_UNCHECKED), 4,
                    tv::i18n::tr(lang, tv::i18n::Key::TrayKeepAwake).c_str());
        // Language submenu: "Follow System" plus every supported language (ids 100+index).
        constexpr UINT kLanguageCmdBase = 100;
        const auto& languages = tv::i18n::allOptions();
        HMENU languageMenu = CreatePopupMenu();
        for (size_t i = 0; i < languages.size(); ++i) {
            const std::string_view code = languages[i].code;
            const std::wstring label = code == "system"
                ? tv::i18n::tr(lang, tv::i18n::Key::LanguageFollowSystem)
                : std::wstring(languages[i].label);
            AppendMenuW(languageMenu, MF_STRING | (code == pref ? MF_CHECKED : MF_UNCHECKED),
                        kLanguageCmdBase + UINT(i), label.c_str());
            if (code == "system") AppendMenuW(languageMenu, MF_SEPARATOR, 0, nullptr);
        }
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(languageMenu),
                    tv::i18n::tr(lang, tv::i18n::Key::TrayLanguage).c_str());
        AppendMenuW(menu, MF_STRING, 5, lang == "vi" ? L"Giới thiệu 1807TailRemote" : L"About 1807TailRemote");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, 2, tv::i18n::tr(lang, tv::i18n::Key::TrayQuit).c_str());
        POINT pt{}; GetCursorPos(&pt); SetForegroundWindow(window);
        auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, window, nullptr);
        DestroyMenu(menu); // also destroys the attached language submenu
        if (choice == 1) panel();
        if (choice == 3) panel(L"--check-updates");
        if (choice == 5) {
            const auto about = L"1807TailRemote " + tv::i18n::toWide(tv::updater::currentVersion()) +
                L"\nnbzezo · " + tv::i18n::toWide(TAILREMOTE_BUILD_COMMIT) +
                L"\n\nhttps://github.com/nbzezo/1807tailremote"
                L"\n\nBased on TailRemote (AGPL-3.0)"
                L"\nhttps://github.com/LewisOrton/tailremote";
            MessageBoxW(window, about.c_str(), L"About 1807TailRemote", MB_OK | MB_ICONINFORMATION);
        }
        if (choice == 4) {
            std::string error;
            if (!tv::setKeepAwake(!tv::keepAwake(), &error))
                MessageBoxW(window, tv::i18n::toWide(error).c_str(), L"1807TailRemote", MB_OK | MB_ICONERROR);
        }
        if (choice == 2 && IsWindow(window)) DestroyWindow(window);
        if (choice >= int(kLanguageCmdBase) && size_t(choice) - kLanguageCmdBase < languages.size()) {
            // The open panel picks the new language up from /api/status on its next poll.
            tv::setLanguagePreference(languages[size_t(choice) - kLanguageCmdBase].code);
        }
        return 0;
    }
    if (msg == WM_DESTROY) { quitting = true; Shell_NotifyIconW(NIM_DELETE, &icon); PostQuitMessage(0); return 0; }
    return DefWindowProcW(window,msg,w,l);
}
}
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR args, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    {
        int wargc = 0;
        if (LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc)) {
            if (wargc >= 2 && std::wstring_view(wargv[1]) == L"--setup") {
                LocalFree(wargv);
                return installer::runInstaller(instance, show);
            }
            if (wargc >= 2 && std::wstring_view(wargv[1]) == L"--panel") {
                LocalFree(wargv);
                return tv::runPanel(instance, args ? args : L"", show);
            }
            if (wargc >= 2 && std::wstring_view(wargv[1]) == L"--apply-update") {
                std::vector<std::wstring> uargs;
                for (int i = 1; i < wargc; ++i) uargs.emplace_back(wargv[i]);
                LocalFree(wargv);
                return tv::updater::runApplyUpdate(uargs);
            }
            if (wargc >= 2 && std::wstring_view(wargv[1]) == L"--install-vdd") {
                std::vector<std::wstring> vargs;
                for (int i = 1; i < wargc; ++i) vargs.emplace_back(wargv[i]);
                LocalFree(wargv);
                return tv::vdd::runInstallVdd(vargs);
            }
            LocalFree(wargv);
        }
    }
    auto cliArgs = tv::commandLineArgs();
    if (tv::isCliCommand(cliArgs)) return tv::runCli(cliArgs, true);
    std::wstring_view arg(args ? args : L"");
    if (arg == L"--service") return tv::runService();
    if (arg == L"--install-service") return tv::installService();
    if (arg == L"--uninstall-service") return tv::uninstallService();
    if (arg == L"--host") {
        HANDLE single = CreateMutexW(nullptr, FALSE, L"Global\\TailRemote.Host");
        if (!single) return 1;
        if (GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(single); return 0; }
        HANDLE stopEvt = OpenEventW(SYNCHRONIZE, FALSE, L"Global\\TailRemote.ServiceStop");
        std::thread watcher([stopEvt] {
            if (!stopEvt) return;
            WaitForSingleObject(stopEvt, INFINITE);
            quitting = true;
            CloseHandle(stopEvt);
        });
        int result = 0;
        RoInitialize(RO_INIT_MULTITHREADED);
        std::string err;
        if (!tv::serve(false, quitting, nullptr, nullptr, nullptr, &err)) {
            OutputDebugStringA(err.c_str());
            result = 1;
        }
        RoUninitialize();
        quitting = true;
        if (watcher.joinable()) watcher.detach();
        CloseHandle(single);
        return result;
    }

    const bool serviceMode = tv::serviceManaged() || isServiceHostRunning();
    HANDLE hostSingle = nullptr;
    if (!serviceMode) {
        hostSingle = CreateMutexW(nullptr, FALSE, L"Local\\TailRemote.Host");
        if (!hostSingle) return 1;
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            if (arg != L"--tray") panel();
            CloseHandle(hostSingle);
            return 0;
        }
    }
    HANDLE traySingle = acquireTrayMutexWithHandoff(serviceMode, arg != L"--tray");
    if (!traySingle) {
        if (hostSingle) CloseHandle(hostSingle);
        return 0;
    }
    tv::ensureDefaultLaunchAtLogin();

    taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW wc{};
    wc.lpfnWndProc = messages; wc.hInstance = instance; wc.lpszClassName = L"TailRemoteHost";
    RegisterClassW(&wc);
    HWND window = CreateWindowW(wc.lpszClassName, L"1807TailRemote", 0, 0,0,0,0,nullptr,nullptr,instance,nullptr);
    if (!window) {
        CloseHandle(traySingle);
        if (hostSingle) CloseHandle(hostSingle);
        return 1;
    }
    icon.hWnd = window; icon.uID = 1; icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    icon.uCallbackMessage = tray; icon.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wcscpy_s(icon.szTip,L"1807TailRemote");
    Shell_NotifyIconW(NIM_ADD, &icon);
    int result = 0;
    std::thread host;
    std::thread bridge;
    if (serviceMode) bridge = std::thread(tv::runWgcTrayBridgeServer, std::cref(quitting));
    if (!serviceMode) {
        host = std::thread([&]{
            RoInitialize(RO_INIT_MULTITHREADED);
            std::string err;
            if (!tv::serve(false, quitting, nullptr, nullptr, nullptr, &err)) {
                std::wstring text = tv::i18n::toWide(err);
                OutputDebugStringW(text.c_str());
                MessageBoxW(nullptr, text.c_str(), L"1807TailRemote", MB_ICONERROR);
                result = 1;
            }
            PostMessageW(window,WM_CLOSE,0,0);
            RoUninitialize();
        });
    }
    if (arg != L"--tray") {
        if (serviceMode) waitForServiceHost(2000);
        panel();
    }
    MSG msg{}; while (GetMessageW(&msg,nullptr,0,0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    quitting = true;
    if (bridge.joinable()) bridge.join();
    if (host.joinable()) host.join();
    CloseHandle(traySingle);
    if (hostSingle) CloseHandle(hostSingle);
    return result;
}
