#include "InstallerInternal.h"
#include "I18n.h"
#include "SetupError.h"
#include "WinFs.h"
#include <windows.h>
#include <shellapi.h>
#include <userenv.h>
#include <wtsapi32.h>
#include <cwchar>
#include <string_view>

namespace installer {
namespace {

std::wstring quoteWin32Arg(const std::wstring &arg) {
    std::wstring out = L"\"";
    for (size_t i = 0; i < arg.size(); ++i) {
        size_t bs = 0;
        while (i < arg.size() && arg[i] == L'\\') {
            ++bs;
            ++i;
        }
        if (i == arg.size()) {
            out.append(bs * 2, L'\\');
            break;
        } else if (arg[i] == L'"') {
            out.append(bs * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(bs, L'\\');
            out.push_back(arg[i]);
        }
    }
    out.push_back(L'"');
    return out;
}

bool isRunningAsSystem() {
    SID_IDENTIFIER_AUTHORITY ntAuth = SECURITY_NT_AUTHORITY;
    PSID sysSid = nullptr;
    if (!AllocateAndInitializeSid(&ntAuth, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &sysSid))
        return false;
    BOOL isMember = FALSE;
    CheckTokenMembership(nullptr, sysSid, &isMember);
    FreeSid(sysSid);
    if (isMember != FALSE) return true;
    DWORD sessionId = 0;
    return ProcessIdToSessionId(GetCurrentProcessId(), &sessionId) && sessionId == 0;
}

bool launchTrayInActiveUserSession(const std::wstring &app, const std::wstring &installDir, bool openPanel) {
    DWORD sessionId = WTSGetActiveConsoleSessionId();
    if (sessionId == 0xFFFFFFFF) return false;
    HANDLE userToken = nullptr;
    if (!WTSQueryUserToken(sessionId, &userToken)) return false;

    LPVOID envBlock = nullptr;
    const BOOL hasEnv = CreateEnvironmentBlock(&envBlock, userToken, FALSE);

    std::wstring cmd = quoteWin32Arg(app);
    if (!openPanel) cmd += L" --tray";
    wchar_t desktop[] = L"winsta0\\default";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.lpDesktop = desktop;
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWNORMAL;
    PROCESS_INFORMATION pi{};
    const DWORD flags = hasEnv ? CREATE_UNICODE_ENVIRONMENT : 0;
    const BOOL ok = CreateProcessAsUserW(
        userToken, app.c_str(), cmd.data(), nullptr, nullptr, FALSE,
        flags, hasEnv ? envBlock : nullptr, installDir.c_str(), &si, &pi);
    if (ok) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (hasEnv && envBlock) DestroyEnvironmentBlock(envBlock);
    CloseHandle(userToken);
    return ok != FALSE;
}

} // namespace

InstallerLaunchArgs parseInstallerCommandLine(const std::wstring &defaultDir, std::string &langOut) {
    InstallerLaunchArgs out;
    out.workerDir = defaultDir;
    int argc = 0;
    bool fromBootstrap = false;
    bool gotSetupExe = false;
    bool gotPayloadDir = false;
    if (LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        auto ieq = [](const wchar_t *a, const wchar_t *b) { return _wcsicmp(a, b) == 0; };
        for (int i = 1; i < argc; ++i) {
            std::wstring_view arg(argv[i]);
            if (arg == L"--setup") continue;
            else if (arg == L"--from-bootstrap" && i <= 2) fromBootstrap = true;
            else if (arg == L"--setup-exe" && i + 1 < argc) {
                ++i;
                if (!gotSetupExe) { gSetupExe = argv[i]; gotSetupExe = true; }
            } else if (arg == L"--payload-dir" && i + 1 < argc) {
                ++i;
                if (!gotPayloadDir) { gPayloadDir = argv[i]; gotPayloadDir = true; }
            } else if (arg == L"--parent-pid" && i + 1 < argc) {
                ++i;
                if (!fromBootstrap) gSetupUiPid = wcstoul(argv[i], nullptr, 10);
            } else if (arg == L"--uninstall") out.uninstall = true;
            else if (ieq(argv[i], L"/VERYSILENT") || ieq(argv[i], L"/SILENT") ||
                     ieq(argv[i], L"/S") || ieq(argv[i], L"/quiet") || ieq(argv[i], L"/q") ||
                     ieq(argv[i], L"--silent")) out.silent = true;
            else if (arg == L"--open-panel") out.openPanelAfterSilent = true;
            else if (arg == L"--remote-unlock") out.silentRemoteUnlock = true;
            else if (arg == L"--no-remote-unlock") out.silentRemoteUnlock = false;
            else if (arg == L"--lang" && i + 1 < argc) langOut = tv::i18n::resolveLanguage(tv::i18n::toUtf8(argv[++i]));
            else if (arg == L"--run-uninstall" && !fromBootstrap) out.runUninstallWorker = true;
            else if (arg == L"--run-install" && !fromBootstrap) {
                out.runInstallWorker = true;
                if (i + 1 < argc) out.workerDir = argv[++i];
                if (i + 1 < argc) out.workerSvc = (std::wstring_view(argv[++i]) == L"1");
                if (i + 1 < argc) out.workerDesk = (std::wstring_view(argv[++i]) == L"1");
            }
        }
        LocalFree(argv);
    }
    return out;
}

std::optional<int> runInstallerWorkerOrSilent(const InstallerLaunchArgs &args, const std::wstring &installDir) {
    if (args.runInstallWorker) {
        std::wstring err;
        uint32_t code = 0;
        bool ok = performInstall(args.workerDir, args.workerSvc, args.workerDesk, err, &code);
        return ok ? 0 : static_cast<int>(code ? code : 1u);
    }
    if (args.runUninstallWorker) {
        std::wstring err;
        uint32_t code = 0;
        bool ok = performUninstall(err, &code);
        return ok ? 0 : static_cast<int>(code ? code : 1u);
    }
    if (args.silent) {
        if (!isElevated()) {
            SHELLEXECUTEINFOW sei{sizeof sei};
            sei.fMask = SEE_MASK_NOCLOSEPROCESS;
            sei.lpVerb = L"runas";
            auto exe = selfPath();
            sei.lpFile = exe.c_str();
            std::wstring elevParams = L"--setup --parent-pid " + std::to_wstring(GetCurrentProcessId());
            if (!gSetupExe.empty()) elevParams += L" --setup-exe " + quoteWin32Arg(gSetupExe);
            if (!gPayloadDir.empty()) elevParams += L" --payload-dir " + quoteWin32Arg(gPayloadDir);
            elevParams += args.uninstall ? L" --uninstall /VERYSILENT" : L" /VERYSILENT";
            if (!args.uninstall) {
                if (args.openPanelAfterSilent) elevParams += L" --open-panel";
                if (args.silentRemoteUnlock.has_value())
                    elevParams += *args.silentRemoteUnlock ? L" --remote-unlock" : L" --no-remote-unlock";
            }
            sei.lpParameters = elevParams.c_str();
            sei.nShow = SW_HIDE;
            if (!ShellExecuteExW(&sei)) return 1;
            DWORD code = 1;
            if (sei.hProcess) {
                DWORD wait = WaitForSingleObject(sei.hProcess, 120000);
                if (wait == WAIT_OBJECT_0) {
                    GetExitCodeProcess(sei.hProcess, &code);
                } else if (wait == WAIT_TIMEOUT) {
                    code = tv::packSetupError(args.uninstall ? tv::SetupStage::Uninstall : tv::SetupStage::ServiceStart,
                                              ERROR_TIMEOUT);
                }
                CloseHandle(sei.hProcess);
            }
            return static_cast<int>(code);
        }
        std::wstring err;
        uint32_t code = 0;
        bool installSvc = args.silentRemoteUnlock.value_or(isServiceInstalled());
        bool ok = args.uninstall ? performUninstall(err, &code)
                                 : performInstall(installDir, installSvc, false, err, &code);
        if (ok && !args.uninstall) {
            auto app = tv::fs::join(installDir, L"TailRemote.exe");
            if (tv::fs::exists(app)) {
                if (isRunningAsSystem()) {
                    launchTrayInActiveUserSession(app, installDir, args.openPanelAfterSilent);
                } else {
                    ShellExecuteW(nullptr, L"open", app.c_str(), args.openPanelAfterSilent ? nullptr : L"--tray",
                                  installDir.c_str(), SW_SHOWNORMAL);
                }
            }
        }
        return ok ? 0 : static_cast<int>(code ? code : 1u);
    }
    return std::nullopt;
}

bool runElevatedSetupWorker(HWND owner, bool uninstall, const std::wstring &dir, bool svc, bool desk,
                            std::wstring &errOut) {
    std::wstring params = L"--setup --parent-pid " + std::to_wstring(GetCurrentProcessId());
    if (!gSetupExe.empty()) params += L" --setup-exe " + quoteWin32Arg(gSetupExe);
    if (!gPayloadDir.empty()) params += L" --payload-dir " + quoteWin32Arg(gPayloadDir);
    params += uninstall
        ? L" --run-uninstall"
        : (L" --run-install " + quoteWin32Arg(dir) + L" " + (svc ? L"1 " : L"0 ") + (desk ? L"1" : L"0"));
    SHELLEXECUTEINFOW sei{sizeof sei};
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    auto exe = selfPath();
    sei.lpFile = exe.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) {
        DWORD code = GetLastError();
        errOut = (code == ERROR_CANCELLED) ? L"CANCELLED" : L"Administrator approval required.";
        return false;
    }
    if (!sei.hProcess) {
        errOut = uninstall ? L"Uninstall could not be completed." : L"Installation could not be completed.";
        return false;
    }
    DWORD wait = WaitForSingleObject(sei.hProcess, 120000);
    DWORD code = 1;
    if (wait == WAIT_OBJECT_0) {
        GetExitCodeProcess(sei.hProcess, &code);
    }
    CloseHandle(sei.hProcess);
    if (wait == WAIT_TIMEOUT) {
        errOut = uninstall ? L"Uninstall timed out." : L"Installation timed out.";
        return false;
    }
    if (wait != WAIT_OBJECT_0) {
        errOut = uninstall ? L"Uninstall could not be completed." : L"Installation could not be completed.";
        return false;
    }
    if (code != 0) {
        errOut = tv::formatSetupError(code, uninstall);
        return false;
    }
    return true;
}

} // namespace installer
