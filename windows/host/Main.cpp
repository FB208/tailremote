#include "media/TimerResolution.h"
#include "media/WgcTrayBridge.h"
#include "cli/Cli.h"
#include "Firewall.h"
#include "Host.h"
#include "I18n.h"
#include "Json.h"
#include "Service.h"
#include "SettingsStore.h"
#include "Tailnet.h"
#include "transfer/Transfer.h"
#include "updater/Updater.h"
#include "VirtualDisplay.h"
#include "WinFs.h"
#include <windows.h>
#include "HttpClient.h"
#include <objbase.h>
#include <shellapi.h>
#include <roapi.h>
#include <algorithm>
#include <memory>
#include <mutex>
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
std::atomic_bool quitRequested = false;
HANDLE stopEvent = nullptr;
NOTIFYICONDATAW icon{sizeof(icon)};
constexpr UINT tray = WM_APP + 1;
constexpr UINT msgStartupWarning = WM_APP + 2;
constexpr UINT msgOpenPanel = WM_APP + 3;
constexpr wchar_t kPanelWindowClass[] = L"TailRemote.NativePanel";
constexpr wchar_t kPanelPortProp[] = L"TailRemote.ApiPort";
UINT taskbarCreatedMsg = 0;

struct LaunchedPanel {
    HANDLE process = nullptr;
    DWORD pid = 0;
};

std::mutex panelLaunchMutex;
std::vector<LaunchedPanel> launchedPanels;
std::vector<DWORD> quitClosedPanelPids;

std::mutex startupWarningMutex;
std::wstring startupWarningText;

struct TrayUpdateState {
    std::string state;
    std::string available;
};

std::mutex trayUpdateMutex;
TrayUpdateState trayUpdateState;

uint16_t trayApiPort() {
    static const uint16_t cached = []() -> uint16_t {
        wchar_t buf[16]{};
        DWORD n = GetEnvironmentVariableW(L"TAILREMOTE_PANEL_PORT", buf, ARRAYSIZE(buf));
        if (n > 0 && n < ARRAYSIZE(buf)) {
            wchar_t* end = nullptr;
            unsigned long v = wcstoul(buf, &end, 10);
            if (end && *end == L'\0' && v >= 1024 && v <= 65535) {
                return static_cast<uint16_t>(v);
            }
        }
        return 17581;
    }();
    return cached;
}

bool fetchTrayUpdateState(TrayUpdateState& out) {
    const uint16_t port = trayApiPort();
    std::wstring headers = L"Origin: http://127.0.0.1:" + std::to_wstring(port) + L"\r\n";
    if (const std::string localKey = tv::settings::readLocalKey(); !localKey.empty()) {
        headers += tv::settings::kLocalKeyHeaderW;
        headers += L": ";
        headers += tv::i18n::toWide(localKey);
        headers += L"\r\n";
    }
    tv::http::RequestOptions opts;
    opts.method = L"GET";
    opts.path = L"/api/status";
    opts.headers = headers.c_str();
    opts.maxBytes = 256 * 1024;
    opts.shouldCancel = [] { return quitting.load(); };
    auto resp = tv::http::requestDirect(L"127.0.0.1", port, opts, 500, 500, 500, 1000);
    if (!resp.transportOk || resp.truncated || resp.status != 200) return false;
    auto doc = tv::JsonDoc::parse(resp.body);
    if (!doc) return false;
    auto u = doc.root()["update"];
    if (!u.isObject()) return false;
    out.state = u.str("state", "idle");
    out.available = u.str("available");
    return true;
}

void sleepInterruptible(DWORD ms) {
    if (stopEvent) {
        WaitForSingleObject(stopEvent, ms);
        return;
    }
    const ULONGLONG deadline = GetTickCount64() + ms;
    while (!quitting && GetTickCount64() < deadline) {
        Sleep(100);
    }
}

void pollUpdateStateLoop() {
    sleepInterruptible(2000);
    while (!quitting) {
        TrayUpdateState next;
        bool inFlight = false;
        if (fetchTrayUpdateState(next)) {
            inFlight = (next.state == "downloading" ||
                        next.state == "verifying" ||
                        next.state == "installing");
            std::lock_guard lock(trayUpdateMutex);
            trayUpdateState = std::move(next);
        }
        sleepInterruptible(inFlight ? 2000 : 15000);
    }
}

std::wstring trayUpdateLabel(std::string_view lang, const TrayUpdateState& u) {
    if (u.state == "downloading") return tv::i18n::tr(lang, tv::i18n::Key::UpdateDownloading);
    if (u.state == "verifying") return tv::i18n::tr(lang, tv::i18n::Key::UpdateVerifying);
    if (u.state == "installing") return tv::i18n::tr(lang, tv::i18n::Key::UpdateInstalling);
    if (!u.available.empty()) {
        return tv::i18n::format(
            tv::i18n::tr(lang, tv::i18n::Key::TrayUpdateAvailableFmt),
            L"{version}",
            tv::i18n::toWide(u.available));
    }
    return {};
}

bool isMutexPresent(const wchar_t* name) {
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, name);
    if (m) {
        CloseHandle(m);
        return true;
    }
    return GetLastError() == ERROR_ACCESS_DENIED;
}

bool isServiceHostRunning() {
    return isMutexPresent(L"Global\\TailRemote.Host");
}

void waitForServiceHost(DWORD timeoutMs) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while (!quitting && !isServiceHostRunning() && GetTickCount64() < deadline) {
        Sleep(100);
    }
}

bool spawnPanelProcess(const wchar_t* params, PROCESS_INFORMATION& pi) {
    auto dir = tv::executableDirectory();
    auto app = tv::fs::join(dir, L"TailRemote.exe");
    std::wstring cmdLine = L"\"" + app + L"\" --panel";
    if (params && *params) {
        cmdLine += L" ";
        cmdLine += params;
    }
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWNORMAL;
    if (!CreateProcessW(app.c_str(), cmdLine.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
        return false;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    return true;
}

void requestOpenPanelOnExistingTray() {
    const ULONGLONG deadline = GetTickCount64() + 5000;
    while (true) {
        if (HWND existing = FindWindowW(L"TailRemoteHost", nullptr)) {
            DWORD pid = 0;
            if (GetWindowThreadProcessId(existing, &pid) && pid) {
                AllowSetForegroundWindow(pid);
            }
            if (PostMessageW(existing, msgOpenPanel, 0, 0)) return;
            if (GetLastError() == ERROR_ACCESS_DENIED) {
                PROCESS_INFORMATION pi{};
                if (spawnPanelProcess(nullptr, pi)) CloseHandle(pi.hProcess);
            }
            return;
        }
        if (!isMutexPresent(L"Local\\TailRemote.Tray") && !isMutexPresent(L"Local\\TailRemote.Host")) {
            return;
        }
        if (GetTickCount64() >= deadline) return;
        Sleep(25);
    }
}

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

HANDLE acquireTrayMutexWithHandoff(bool serviceMode, bool managedService, bool openPanelOnExisting) {
    HANDLE traySingle = CreateMutexW(nullptr, FALSE, L"Local\\TailRemote.Tray");
    const DWORD err = GetLastError();
    const bool trayExists = (traySingle && err == ERROR_ALREADY_EXISTS) ||
                            (!traySingle && err == ERROR_ACCESS_DENIED);
    if (!traySingle && !trayExists) return nullptr;
    if (!trayExists) return traySingle;

    // Wait for an existing Local\TailRemote.Tray mutex to clear during mode transitions.
    bool shouldReplace = !serviceMode;
    if (serviceMode && isMutexPresent(L"Local\\TailRemote.Host")) {
        shouldReplace = true;
    }
    if (!shouldReplace) {
        if (openPanelOnExisting) {
            if (managedService) {
                auto sr = tv::ensureServiceRunning(true);
                if (sr.status == tv::ServiceStartStatus::Failed && !sr.error.empty()) {
                    std::wstring text = tv::i18n::toWide(sr.error);
                    OutputDebugStringW(text.c_str());
                    MessageBoxW(nullptr, text.c_str(), L"TailRemote", MB_ICONWARNING);
                }
                if (sr.status == tv::ServiceStartStatus::AlreadyRunning ||
                    sr.status == tv::ServiceStartStatus::Started) {
                    waitForServiceHost(5000);
                }
            } else if (serviceMode) {
                waitForServiceHost(2000);
            }
            requestOpenPanelOnExistingTray();
        }
        if (traySingle) CloseHandle(traySingle);
        return nullptr;
    }

    if (traySingle) CloseHandle(traySingle);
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

void pruneExitedPanelsLocked() {
    auto it = launchedPanels.begin();
    while (it != launchedPanels.end()) {
        if (!it->process || WaitForSingleObject(it->process, 0) != WAIT_TIMEOUT) {
            if (it->process) CloseHandle(it->process);
            it = launchedPanels.erase(it);
        } else {
            ++it;
        }
    }
}

void panel(const wchar_t* params = nullptr) {
    std::lock_guard lock(panelLaunchMutex);
    if (quitting.load()) return;
    pruneExitedPanelsLocked();
    PROCESS_INFORMATION pi{};
    if (spawnPanelProcess(params, pi)) {
        launchedPanels.push_back({pi.hProcess, pi.dwProcessId});
    }
}

void closeOpenPanelsForPort(uint16_t targetPort, std::vector<DWORD>& closedPids, bool* accessDeniedOut = nullptr) {
    struct EnumCtx {
        uint16_t targetPort = 17581;
        std::vector<DWORD>* closedPids = nullptr;
        bool accessDenied = false;
    } ctx{targetPort, &closedPids};
    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<EnumCtx*>(lp);
        wchar_t cls[64]{};
        if (!GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) || wcscmp(cls, kPanelWindowClass) != 0) return TRUE;
        const auto rawPort = reinterpret_cast<uintptr_t>(GetPropW(hwnd, kPanelPortProp));
        const uint16_t port = (rawPort >= 1024 && rawPort <= 65535) ? static_cast<uint16_t>(rawPort) : 17581;
        if (port != c->targetPort) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid && std::find(c->closedPids->begin(), c->closedPids->end(), pid) != c->closedPids->end()) {
            return TRUE;
        }
        if (PostMessageW(hwnd, WM_CLOSE, 0, 0)) {
            if (pid) c->closedPids->push_back(pid);
        } else if (GetLastError() == ERROR_ACCESS_DENIED) {
            c->accessDenied = true;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    if (accessDeniedOut) *accessDeniedOut = ctx.accessDenied;
}

bool hasPendingUnclosedPanel(const std::vector<DWORD>& closedPids) {
    std::lock_guard lock(panelLaunchMutex);
    pruneExitedPanelsLocked();
    for (const auto& entry : launchedPanels) {
        if (std::find(closedPids.begin(), closedPids.end(), entry.pid) == closedPids.end()) {
            return true;
        }
    }
    return false;
}

bool isPanelMutexPresent(uint16_t port) {
    std::wstring name = (port != 17581)
        ? (L"Local\\TailRemote.NativePanel." + std::to_wstring(port))
        : L"Local\\TailRemote.NativePanel";
    return isMutexPresent(name.c_str());
}

void finishClosingPanelForQuit() {
    if (!quitRequested) return;
    const uint16_t port = trayApiPort();
    auto needsWait = [&] {
        return hasPendingUnclosedPanel(quitClosedPanelPids) ||
               (quitClosedPanelPids.empty() && isPanelMutexPresent(port));
    };
    if (!needsWait()) return;
    const ULONGLONG deadline = GetTickCount64() + 3000;
    while (GetTickCount64() < deadline) {
        bool accessDenied = false;
        closeOpenPanelsForPort(port, quitClosedPanelPids, &accessDenied);
        if (accessDenied || !needsWait()) return;
        Sleep(25);
    }
    closeOpenPanelsForPort(port, quitClosedPanelPids);
    std::lock_guard lock(panelLaunchMutex);
    pruneExitedPanelsLocked();
    for (const auto& entry : launchedPanels) {
        if (std::find(quitClosedPanelPids.begin(), quitClosedPanelPids.end(), entry.pid) == quitClosedPanelPids.end()) {
            TerminateProcess(entry.process, 0);
        }
    }
}

LRESULT CALLBACK messages(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (taskbarCreatedMsg && msg == taskbarCreatedMsg) {
        Shell_NotifyIconW(NIM_ADD, &icon);
        return 0;
    }
    if (msg == msgStartupWarning) {
        std::wstring text;
        {
            std::lock_guard lock(startupWarningMutex);
            text = std::move(startupWarningText);
            startupWarningText.clear();
        }
        if (!quitting && !text.empty()) {
            MessageBoxW(window, text.c_str(), L"TailRemote", MB_ICONWARNING);
        }
        return 0;
    }
    if (msg == msgOpenPanel) { panel(); return 0; }
    if (msg == tray && l == WM_LBUTTONUP) { panel(); return 0; }
    if (msg == tray && l == WM_RBUTTONUP) {
        auto lang = tv::resolvedLanguage();
        TrayUpdateState cachedUpdate;
        {
            std::lock_guard lock(trayUpdateMutex);
            cachedUpdate = trayUpdateState;
        }
        std::wstring updateLabel = trayUpdateLabel(lang, cachedUpdate);
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, tv::i18n::tr(lang, tv::i18n::Key::TrayOpen).c_str());
        if (!updateLabel.empty()) {
            AppendMenuW(menu, MF_STRING, 3, updateLabel.c_str());
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, 2, tv::i18n::tr(lang, tv::i18n::Key::TrayQuit).c_str());
        POINT pt{}; GetCursorPos(&pt); SetForegroundWindow(window);
        auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, window, nullptr);
        DestroyMenu(menu);
        if (choice == 1) panel();
        if (choice == 3) {
            const bool inFlight = cachedUpdate.state == "downloading" ||
                                  cachedUpdate.state == "verifying" ||
                                  cachedUpdate.state == "installing";
            panel(inFlight ? nullptr : L"--check-updates");
        }
        if (choice == 2 && IsWindow(window)) {
            {
                std::lock_guard lock(panelLaunchMutex);
                quitting = true;
                quitRequested = true;
            }
            if (stopEvent) SetEvent(stopEvent);
            closeOpenPanelsForPort(trayApiPort(), quitClosedPanelPids);
            DestroyWindow(window);
        }
        return 0;
    }
    if (msg == WM_DESTROY) {
        quitting = true;
        if (stopEvent) SetEvent(stopEvent);
        Shell_NotifyIconW(NIM_DELETE, &icon);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window,msg,w,l);
}
}
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR args, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    {
        int wargc = 0;
        if (LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc)) {
            if (wargc >= 2 && std::wstring_view(wargv[1]) == L"--read-clipboard-files") {
                LocalFree(wargv);
                return tv::Transfer::runReadClipboardFilesHelper();
            }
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
            if (wargc >= 2 && std::wstring_view(wargv[1]) == L"--sync-firewall") {
                LocalFree(wargv);
                return tv::ensureFirewallRules() ? 0 : 1;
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
    if (arg == L"--start-service") return tv::startService();
    if (arg == L"--request-start-service") return tv::requestStartService();
    if (arg == L"--host") {
        tv::allowHighTimerResolution();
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

    const bool managedService = tv::serviceManaged();
    const bool serviceMode = managedService || isServiceHostRunning();
    HANDLE hostSingle = nullptr;
    if (!serviceMode) {
        hostSingle = CreateMutexW(nullptr, FALSE, L"Local\\TailRemote.Host");
        const DWORD err = GetLastError();
        const bool hostExists = (hostSingle && err == ERROR_ALREADY_EXISTS) ||
                                (!hostSingle && err == ERROR_ACCESS_DENIED);
        if (!hostSingle && !hostExists) return 1;
        if (hostExists) {
            if (arg != L"--tray") requestOpenPanelOnExistingTray();
            if (hostSingle) CloseHandle(hostSingle);
            return 0;
        }
    }
    HANDLE traySingle = acquireTrayMutexWithHandoff(serviceMode, managedService, arg != L"--tray");
    if (!traySingle) {
        if (hostSingle) CloseHandle(hostSingle);
        return 0;
    }
    tv::ensureDefaultLaunchAtLogin();

    taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW wc{};
    wc.lpfnWndProc = messages; wc.hInstance = instance; wc.lpszClassName = L"TailRemoteHost";
    RegisterClassW(&wc);
    HWND window = CreateWindowW(wc.lpszClassName, L"TailRemote", 0, 0,0,0,0,nullptr,nullptr,instance,nullptr);
    if (!window) {
        CloseHandle(traySingle);
        if (hostSingle) CloseHandle(hostSingle);
        return 1;
    }
    icon.hWnd = window; icon.uID = 1; icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    icon.uCallbackMessage = tray; icon.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wcscpy_s(icon.szTip,L"TailRemote");
    Shell_NotifyIconW(NIM_ADD, &icon);
    stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    int result = 0;
    std::thread host;
    std::thread bridge;
    std::thread updatePoller(pollUpdateStateLoop);
    if (serviceMode) bridge = std::thread(tv::runWgcTrayBridgeServer, std::cref(quitting));
    if (!serviceMode) {
        host = std::thread([&]{
            RoInitialize(RO_INIT_MULTITHREADED);
            std::string err;
            if (!tv::serve(false, quitting, nullptr, nullptr, nullptr, &err)) {
                std::wstring text = tv::i18n::toWide(err);
                OutputDebugStringW(text.c_str());
                MessageBoxW(nullptr, text.c_str(), L"TailRemote", MB_ICONERROR);
                result = 1;
            }
            PostMessageW(window,WM_CLOSE,0,0);
            RoUninitialize();
        });
    }
    std::thread serviceStartup;
    const bool openPanel = (arg != L"--tray");
    if (serviceMode && (openPanel || managedService)) {
        serviceStartup = std::thread([openPanel, managedService, window] {
            const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
            bool waitHost = true;
            if (managedService && !quitting) {
                auto sr = tv::ensureServiceRunning(openPanel, &quitting);
                if (sr.status == tv::ServiceStartStatus::InProgress ||
                    sr.status == tv::ServiceStartStatus::Cancelled ||
                    sr.status == tv::ServiceStartStatus::Failed) {
                    waitHost = false;
                }
                if (sr.status == tv::ServiceStartStatus::Failed && openPanel && !quitting && !sr.error.empty()) {
                    std::wstring text = tv::i18n::toWide(sr.error);
                    OutputDebugStringW(text.c_str());
                    {
                        std::lock_guard lock(startupWarningMutex);
                        startupWarningText = std::move(text);
                    }
                    PostMessageW(window, msgStartupWarning, 0, 0);
                }
            }
            if (openPanel && !quitting) {
                if (waitHost) waitForServiceHost(5000);
                if (!quitting) panel();
            }
            if (SUCCEEDED(hr)) CoUninitialize();
        });
    } else if (!serviceMode && openPanel) {
        panel();
    }
    MSG msg{}; while (GetMessageW(&msg,nullptr,0,0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    quitting = true;
    if (stopEvent) SetEvent(stopEvent);
    if (serviceStartup.joinable()) serviceStartup.join();
    finishClosingPanelForQuit();
    if (updatePoller.joinable()) updatePoller.join();
    if (bridge.joinable()) bridge.join();
    if (host.joinable()) host.join();
    {
        std::lock_guard lock(panelLaunchMutex);
        for (auto& entry : launchedPanels) {
            if (entry.process) CloseHandle(entry.process);
        }
        launchedPanels.clear();
    }
    if (stopEvent) {
        CloseHandle(stopEvent);
        stopEvent = nullptr;
    }
    CloseHandle(traySingle);
    if (hostSingle) CloseHandle(hostSingle);
    return result;
}
