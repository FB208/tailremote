#include "BrowserSelect.h"
#include "PanelState.h"
#include "WinFs.h"

namespace panel_ui {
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
std::wstring findAppPathExe(const wchar_t *exeName) {
    std::wstring subkey = L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\";
    subkey += exeName;
    const HKEY kRoots[] = {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
    for (HKEY root : kRoots) {
        wchar_t buf[MAX_PATH]{};
        DWORD sz = sizeof(buf);
        if (RegGetValueW(root, subkey.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS &&
            buf[0] != L'\0') {
            std::wstring path = normalizeExePath(buf);
            if (!path.empty() && tv::fs::exists(path))
                return path;
        }
    }
    return {};
}

std::wstring findInKnownFolders(std::initializer_list<KNOWNFOLDERID> folders,
                                std::initializer_list<const wchar_t *> relPaths) {
    for (const wchar_t *rel : relPaths) {
        for (const auto &folderId : folders) {
            PWSTR folder = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(folderId, 0, nullptr, &folder)) && folder) {
                auto candidate = tv::fs::join(folder, rel);
                CoTaskMemFree(folder);
                if (tv::fs::exists(candidate))
                    return candidate;
            }
        }
    }
    return {};
}

std::wstring findInstalledBrowser(BrowserFamily family) {
    switch (family) {
    case BrowserFamily::Chrome:
        if (auto p = findAppPathExe(L"chrome.exe"); !p.empty() && isRecognizedChromiumAppModeExe(p))
            return p;
        return findInKnownFolders(
            {FOLDERID_ProgramFiles, FOLDERID_ProgramFilesX86, FOLDERID_LocalAppData},
            {L"Google\\Chrome\\Application\\chrome.exe",
             L"Google\\Chrome Beta\\Application\\chrome.exe",
             L"Google\\Chrome Dev\\Application\\chrome.exe",
             L"Google\\Chrome SxS\\Application\\chrome.exe"});
    case BrowserFamily::Edge:
        if (auto p = findAppPathExe(L"msedge.exe"); !p.empty())
            return p;
        return findInKnownFolders(
            {FOLDERID_ProgramFilesX86, FOLDERID_ProgramFiles, FOLDERID_LocalAppData},
            {L"Microsoft\\Edge\\Application\\msedge.exe",
             L"Microsoft\\Edge Beta\\Application\\msedge.exe",
             L"Microsoft\\Edge Dev\\Application\\msedge.exe",
             L"Microsoft\\Edge SxS\\Application\\msedge.exe"});
    case BrowserFamily::Brave:
        if (auto p = findAppPathExe(L"brave.exe"); !p.empty())
            return p;
        return findInKnownFolders(
            {FOLDERID_ProgramFiles, FOLDERID_ProgramFilesX86, FOLDERID_LocalAppData},
            {L"BraveSoftware\\Brave-Browser\\Application\\brave.exe",
             L"BraveSoftware\\Brave-Browser-Beta\\Application\\brave.exe",
             L"BraveSoftware\\Brave-Browser-Nightly\\Application\\brave.exe"});
    case BrowserFamily::Chromium:
        if (auto p = findAppPathExe(L"chromium.exe"); !p.empty())
            return p;
        return findInKnownFolders(
            {FOLDERID_LocalAppData, FOLDERID_ProgramFiles, FOLDERID_ProgramFilesX86},
            {L"Chromium\\Application\\chrome.exe",
             L"Chromium\\Application\\chromium.exe"});
    case BrowserFamily::Helium:
        if (auto p = findAppPathExe(L"helium.exe"); !p.empty())
            return p;
        return findInKnownFolders(
            {FOLDERID_LocalAppData, FOLDERID_ProgramFiles, FOLDERID_ProgramFilesX86},
            {L"imput\\Helium\\Application\\helium.exe",
             L"imput\\Helium\\Application\\chrome.exe",
             L"Helium\\Application\\helium.exe",
             L"Helium\\Application\\chrome.exe"});
    case BrowserFamily::Vivaldi:
        if (auto p = findAppPathExe(L"vivaldi.exe"); !p.empty())
            return p;
        return findInKnownFolders(
            {FOLDERID_LocalAppData, FOLDERID_ProgramFiles, FOLDERID_ProgramFilesX86},
            {L"Vivaldi\\Application\\vivaldi.exe"});
    }
    return {};
}

std::wstring queryDefaultHttpsExe() {
    wchar_t browser[MAX_PATH]{};
    DWORD len = ARRAYSIZE(browser);
    if (SUCCEEDED(AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_EXECUTABLE, L"https", nullptr, browser, &len)) &&
        len > 0) {
        std::wstring clean = normalizeExePath(browser);
        if (!clean.empty() && tv::fs::exists(clean))
            return clean;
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

std::wstring currentDirectQrUrl() {
    if (model.directAddresses.empty())
        return {};
    int idx = std::clamp(directAddrIndex, 0, int(model.directAddresses.size()) - 1);
    const auto &a = model.directAddresses[idx];
    if (!a.qrUrl.empty())
        return a.qrUrl;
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
    if (background && model.url.empty() && model.directEnabled)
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
    const std::wstring defaultExe = queryDefaultHttpsExe();
    if (appMode) {
        if (auto browser = resolveAppModeBrowser(defaultExe, findInstalledBrowser); !browser.empty()) {
            const std::wstring arg = L"--app=" + url;
            if ((INT_PTR)ShellExecuteW(window, L"open", browser.c_str(), arg.c_str(), nullptr, SW_SHOWNORMAL) > 32)
                return true;
        }
    }
    if (!defaultExe.empty() && !isSystemUrlWrapperExe(defaultExe)) {
        const std::wstring arg = L"\"" + url + L"\"";
        if ((INT_PTR)ShellExecuteW(window, L"open", defaultExe.c_str(), arg.c_str(), nullptr, SW_SHOWNORMAL) > 32)
            return true;
    }
    return (INT_PTR)ShellExecuteW(window, nullptr, url.c_str(), nullptr, nullptr, SW_SHOWNORMAL) > 32;
}

void connectPeer(size_t i) {
    if (i >= peers.size())
        return;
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
    auto url = L"https://" + peers[i].dns + L":7443";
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
    case SettingsBtn: {
        const bool isGitHub = (model.updateChannel == "github");
        std::vector<PopupMenuItem> items{
            {4001, T(tv::i18n::Key::UpdateChannelAtomGit), !isGitHub, false},
            {4002, T(tv::i18n::Key::UpdateChannelGitHub), isGitHub, false},
            {0, L"", false, false},
            {4003, T(tv::i18n::Key::UpdateCheckMenu), false, false},
        };
        float maxW = std::max({measureTextWidth(items[0].label, fmtRegular.Get()),
                               measureTextWidth(items[1].label, fmtRegular.Get()),
                               measureTextWidth(items[3].label, fmtRegular.Get())});
        int menuW = std::max<int>(px(164), int(std::ceil(maxW)) + px(50));
        RECT r = controlScreenRect(SettingsBtn);
        UINT choice = showPopupMenu(window, r.right - menuW, r.bottom + px(4), items);
        if (!window || !IsWindow(window))
            return;
        if (choice == 4001 || choice == 4002) {
            std::string nextChannel = (choice == 4002) ? "github" : "atomgit";
            if (model.updateChannel != nextChannel) {
                model.updateChannel = nextChannel;
                HWND owner = window;
                std::thread([owner, nextChannel] {
                    auto doc = tv::MutJsonDoc::object();
                    doc.root().set("updateChannel", nextChannel);
                    postSettings(doc.dump());
                    PostMessageW(owner, triggerSilentUpdateCheck, 0, 0);
                }).detach();
            }
        } else if (choice == 4003) {
            startUpdateCheck(true);
        }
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
        if (model.updateState == "available") {
            promptAvailableUpdate();
        } else if (model.updateState == "error") {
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
