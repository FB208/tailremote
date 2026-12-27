#include "PanelState.h"

namespace panel_ui {

Snapshot model{};
HWND mainWindow = nullptr;
HWND hotButton = nullptr;
ShareTab shareTab = ShareTab::Tailscale;
std::vector<Control> controls(FirstPeer);
int hovered = 0, pressedControl = 0, focused = 0;
int pressedPeerRelay = -1;
int pressedPeerName = -1;
static int hoveredPeerName = -1;
std::wstring copiedPeerDns;
bool keyboardFocus = false;
float tabAnim = 0;
HWND tooltipHwnd = nullptr;
bool startupShowVddGuide = false, startupManualCheck = false, startupSilentCheck = false;
std::string appliedLanguage;
std::optional<QrCode> directQr;
std::wstring directQrText;
int directAddrIndex = 0;
bool directToggleInFlight = false;
std::optional<bool> desiredDirectEnabled;
float currentCardH = 124.0f, targetCardH = 124.0f;
float toggleAnim = 0.0f;
bool userResized = false;
LARGE_INTEGER animLastQpc{}, animQpcFreq{};
bool tsCopied = false, directCopied = false, tsAiCopied = false, dirAiCopied = false;
bool hasFetched = false;
std::optional<bool> pending;
bool discovering = false, stalePeers = false;
std::vector<Peer> peers;
tv::FlatMap<std::wstring, ULONGLONG> connectingPeers;
tv::FlatMap<std::wstring, bool> wakingPeers;
tv::FlatMap<std::wstring, PeerWakeFeedback> peerWakeFeedback;

bool isPeerConnecting(const std::wstring &dns) {
    auto it = connectingPeers.find(dns);
    return it != connectingPeers.end() && GetTickCount64() < it->second;
}
int scrollY = 0;
bool busy = false, settingsBusy = false, serviceBusy = false;
int width = 520, height = 434;
std::optional<QrCode> qr;

static std::vector<int> focusOrder() {
    std::vector<int> order{TabTailscale, TabDirect, SettingsBtn, WinMinBtn, WinCloseBtn, Copy, TsOpenConsole, TsGetTailscale,
                           TsCopyAiBtn, DirPortPill, DirToggle, DirCopyAiBtn, DirAddrCombo, DirCopyBtn, DirResetBtn};
    for (int id = FirstPeer; id < int(controls.size()); ++id) order.push_back(id);
    order.insert(order.end(), {FooterVersion, RemoteUnlock, Login});
    return order;
}

static int hitPeerRelay(POINT pt) {
    for (size_t i = 0; i < peers.size(); ++i) {
        RECT rc = peerRelayLinkRect(i);
        if (!IsRectEmpty(&rc) && PtInRect(&rc, pt))
            return int(i);
    }
    return -1;
}

static int hitPeerName(POINT pt) {
    for (size_t i = 0; i < peers.size(); ++i) {
        RECT rc = peerNameRect(i);
        if (!IsRectEmpty(&rc) && PtInRect(&rc, pt))
            return int(i);
    }
    return -1;
}

static void syncPeerNameTooltip(int idx) {
    if (!tooltipHwnd)
        return;
    if (idx == hoveredPeerName && idx < 0)
        return;
    hoveredPeerName = idx;
    TOOLINFOW tool{sizeof tool};
    tool.hwnd = window;
    tool.uId = kPeerNameTooltipId;
    if (idx >= 0 && size_t(idx) < peers.size() && !peers[idx].url.empty()) {
        tool.rect = peerNameRect(size_t(idx));
        SendMessageW(tooltipHwnd, TTM_NEWTOOLRECTW, 0, LPARAM(&tool));
        updateTooltipText(int(kPeerNameTooltipId), peers[idx].url);
    } else {
        SendMessageW(tooltipHwnd, TTM_NEWTOOLRECTW, 0, LPARAM(&tool));
        updateTooltipText(int(kPeerNameTooltipId), L"");
    }
}

void openTroubleshootingDocs() {
    const wchar_t *path = L"/docs#troubleshooting";
    if (model.language == "zh-Hans") path = L"/zh/docs#troubleshooting";
    else if (model.language == "zh-Hant") path = L"/zh-tw/docs#troubleshooting";
    else if (model.language == "ja") path = L"/ja/docs#troubleshooting";
    else if (model.language == "ko") path = L"/ko/docs#troubleshooting";
    else if (model.language == "de") path = L"/de/docs#troubleshooting";
    else if (model.language == "fr") path = L"/fr/docs#troubleshooting";
    else if (model.language == "es") path = L"/es/docs#troubleshooting";
    else if (model.language == "pt") path = L"/pt/docs#troubleshooting";
    std::wstring url = std::wstring(L"https://tailremote.com") + path;
    openUrl(url);
}

static int hitControl(POINT pt) {
    for (int id = QR; id < int(controls.size()); ++id) {
        if (id == QR || id == DirQrBtn || (id >= StatusLabel && id < FirstPeer)) continue;
        const auto &c = controls[id];
        if (!c.visible || !PtInRect(&c.rect, pt)) continue;
        if (c.scrollable && (pt.y < px(kHeaderH) || pt.y >= px(height - kFooterH))) continue;
        if (c.scrollable && id < FirstPeer && pt.y >= pxf(82 + currentCardH) - scrollY) continue;
        return id;
    }
    return 0;
}

static LRESULT onCreate(HWND w) {
    window = w;
    SetPropW(w, L"TailRemote.ApiPort", reinterpret_cast<HANDLE>(static_cast<uintptr_t>(panel::apiPort())));
    dpi = GetDpiForWindow(w);
    ensureD2D();
    colors();
    shareTab = loadShareTab();
    currentCardH = (shareTab == ShareTab::Tailscale) ? 120.0f : 72.0f;
    targetCardH = currentCardH;
    toggleAnim = model.directEnabled ? 1.0f : 0.0f;

    tabAnim = shareTab == ShareTab::Direct ? 1.f : 0.f;
    MARGINS margins{0, 0, 1, 0};
    DwmExtendFrameIntoClientArea(w, &margins);
    tooltipHwnd = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP,
                                  0, 0, 0, 0, w, nullptr, GetModuleHandleW(nullptr), nullptr);
    for (int id : {int(RemoteUnlock), int(DirPortPill), int(DirResetBtn), int(FooterVersion), int(SettingsBtn), int(kPeerNameTooltipId)}) {
        TOOLINFOW tool{sizeof tool};
        tool.uFlags = TTF_SUBCLASS;
        tool.hwnd = w;
        tool.uId = id;
        SendMessageW(tooltipHwnd, TTM_ADDTOOLW, 0, LPARAM(&tool));
    }
    resetRenderCache();
    hasFetched = false;
    fonts();
    model.remoteUnlock = serviceInstalled();
    render(true);
    SetTimer(w, 1, 2000, nullptr);
    SetTimer(w, 3, 8000, nullptr);
    SetTimer(w, 5, (startupManualCheck || startupSilentCheck || startupShowVddGuide) ? 600 : 5000, nullptr);
    SetTimer(w, 6, 24u * 60u * 60u * 1000u, nullptr);
    refresh();
    beginDiscovery();
    return 0;
}

static LRESULT onLeftButtonDown(HWND w, LPARAM b) {
    POINT pt{GET_X_LPARAM(b), GET_Y_LPARAM(b)};
    if (int relayIdx = hitPeerRelay(pt); relayIdx >= 0) {
        SetFocus(w);
        pressedPeerRelay = relayIdx;
        pressedPeerName = -1;
        pressedControl = 0;
        keyboardFocus = false;
        SetCapture(w);
        return 0;
    }
    if (int nameIdx = hitPeerName(pt); nameIdx >= 0) {
        SetFocus(w);
        pressedPeerName = nameIdx;
        pressedPeerRelay = -1;
        pressedControl = 0;
        keyboardFocus = false;
        SetCapture(w);
        return 0;
    }
    int id = hitControl(pt);
    if (id && controls[id].enabled) {
        SetFocus(w);
        focused = hovered = pressedControl = id;
        pressedPeerRelay = -1;
        pressedPeerName = -1;
        keyboardFocus = false;
        SetCapture(w);
        InvalidateRect(w, nullptr, FALSE);
    }
    return 0;
}

static LRESULT onLeftButtonUp(HWND w, LPARAM b) {
    POINT pt{GET_X_LPARAM(b), GET_Y_LPARAM(b)};
    int relayIdx = pressedPeerRelay;
    pressedPeerRelay = -1;
    int nameIdx = pressedPeerName;
    pressedPeerName = -1;
    int id = pressedControl;
    pressedControl = 0;
    if (GetCapture() == w) ReleaseCapture();
    hovered = hitControl(pt);
    InvalidateRect(w, nullptr, FALSE);
    if (relayIdx >= 0) {
        if (relayIdx == hitPeerRelay(pt)) openTroubleshootingDocs();
        return 0;
    }
    if (nameIdx >= 0) {
        if (nameIdx == hitPeerName(pt) && size_t(nameIdx) < peers.size() && !peers[nameIdx].url.empty()) {
            copyTextToClipboard(peers[nameIdx].url);
            copiedPeerDns = peers[nameIdx].dns;
            SetTimer(w, 11, 1500, nullptr);
            invalidateControl(FirstPeer + nameIdx);
        }
        return 0;
    }
    if (id == hovered) activate(id);
    return 0;
}

static LRESULT onHitTest(HWND w, WPARAM a, LPARAM b) {
    POINT pt{GET_X_LPARAM(b), GET_Y_LPARAM(b)};
    RECT wr{};
    GetWindowRect(w, &wr);
    int border = px(5);
    if (pt.y >= wr.top && pt.y < wr.top + border)
        return HTTOP;
    if (pt.y <= wr.bottom && pt.y > wr.bottom - border)
        return HTBOTTOM;
    LRESULT hit = DefWindowProcW(w, WM_NCHITTEST, a, b);
    if (hit == HTCLIENT) {
        ScreenToClient(w, &pt);
        return hitControl(pt) ? HTCLIENT : HTCAPTION;
    }
    if (hit == HTLEFT || hit == HTRIGHT)
        return HTBORDER;
    if (hit == HTTOPLEFT || hit == HTTOPRIGHT)
        return HTTOP;
    if (hit == HTBOTTOMLEFT || hit == HTBOTTOMRIGHT)
        return HTBOTTOM;
    return hit;
}

LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM a, LPARAM b) {
    switch (msg) {
    case WM_CREATE:
        return onCreate(w);
    case WM_PAINT:
        paint();
        return 0;
    case WM_GETOBJECT:
        return handlePanelGetObject(w, a, b);
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE: {
        POINT pt{GET_X_LPARAM(b), GET_Y_LPARAM(b)};
        int id = hitControl(pt);
        if (hovered != id) {
            hovered = id;
            InvalidateRect(w, nullptr, FALSE);
        }
        syncPeerNameTooltip(hitPeerName(pt));
        TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, w};
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_SETCURSOR: {
        if (LOWORD(b) == HTCLIENT) {
            POINT pt{};
            if (GetCursorPos(&pt) && ScreenToClient(w, &pt) &&
                (hitPeerRelay(pt) >= 0 || hitPeerName(pt) >= 0 || hitControl(pt) == TsGetTailscale)) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;
    }
    case WM_MOUSELEAVE:
        hovered = 0;
        syncPeerNameTooltip(-1);
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        return onLeftButtonDown(w, b);
    case WM_LBUTTONUP:
        return onLeftButtonUp(w, b);
    case WM_CAPTURECHANGED:
        pressedControl = 0;
        pressedPeerRelay = -1;
        pressedPeerName = -1;
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_SETFOCUS:
        startUpdateCheck(false);
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_KILLFOCUS:
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_KEYDOWN:
        if (a == VK_TAB) {
            auto order = focusOrder();
            std::erase_if(order, [](int id) { return !controls[id].visible || !controls[id].enabled; });
            if (order.empty()) return 0;
            auto it = std::find(order.begin(), order.end(), focused);
            if (GetKeyState(VK_SHIFT) < 0) focused = *(it == order.begin() || it == order.end() ? order.end()-1 : it-1);
            else focused = it == order.end() || it+1 == order.end() ? order.front() : *(it+1);
            keyboardFocus = true;
            const auto &c = controls[focused];
            if (c.scrollable) {
                scrollY += std::min(0L, c.rect.top - px(kHeaderH)) +
                           std::max(0L, c.rect.bottom - px(height - kFooterH));
            }
            layout();
            return 0;
        }
        if (a == VK_SPACE || a == VK_RETURN) {
            if (!(b & (1L << 30))) activate(focused);
            return 0;
        }
        break;
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
    case WM_THEMECHANGED:
        if (window) {
            discardPanelTarget();
            colors();
            fonts();
            layout();
            startCardAnimation();
            RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE);
        }
        break;
    case WM_SIZE:
        if (a != SIZE_MINIMIZED && LOWORD(b) > 0 && HIWORD(b) > 0) {
            layout();
            startCardAnimation();
            if (IsWindowVisible(w))
                RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        }
        return 0;
    case WM_MOUSEWHEEL: {
        int delta = MulDiv(GET_WHEEL_DELTA_WPARAM(a), px(48), WHEEL_DELTA);
        scrollY = std::clamp(scrollY - delta, 0, maxContentScroll());
        layout();
        return 0;
    }
    case WM_NCCALCSIZE: {
        if (a == TRUE) {
            auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(b);
            int curDpi = GetDpiForWindow(w);
            int frameX = GetSystemMetricsForDpi(SM_CXFRAME, curDpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, curDpi);
            int frameY = GetSystemMetricsForDpi(SM_CYFRAME, curDpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, curDpi);
            params->rgrc[0].left += frameX;
            params->rgrc[0].right -= frameX;
            params->rgrc[0].bottom -= frameY;
            return 0;
        }
        return 0;
    }
    case WM_NCHITTEST:
        return onHitTest(w, a, b);
    case WM_ENTERSIZEMOVE:
        userResized = true;
        return 0;
    case WM_SIZING: {
        auto *rc = reinterpret_cast<RECT *>(b);
        int frameX = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        int frameY = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        int fixedW = px(kDefaultW) + frameX * 2;
        int minH = px(kMinH) + frameY;
        int maxH = px(kMaxH) + frameY;
        rc->right = rc->left + fixedW;
        int curH = rc->bottom - rc->top;
        if (curH < minH) {
            if (a == WMSZ_TOP || a == WMSZ_TOPLEFT || a == WMSZ_TOPRIGHT)
                rc->top = rc->bottom - minH;
            else
                rc->bottom = rc->top + minH;
        } else if (curH > maxH) {
            if (a == WMSZ_TOP || a == WMSZ_TOPLEFT || a == WMSZ_TOPRIGHT)
                rc->top = rc->bottom - maxH;
            else
                rc->bottom = rc->top + maxH;
        }
        return TRUE;
    }
    case WM_GETMINMAXINFO: {
        auto limits = (MINMAXINFO *)b;
        int frameX = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        int frameY = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        limits->ptMinTrackSize = {MulDiv(400, dpi, 96) + frameX * 2, MulDiv(315, dpi, 96) + frameY};
        return 0;
    }
    case WM_DPICHANGED: {
        discardPanelTarget();
        if (HIWORD(a) >= 96)
            dpi = HIWORD(a);
        fonts();
        if (auto r = reinterpret_cast<const RECT *>(b)) {
            SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER);
        } else {
            fitWindowHeight();
        }
        layout();
        RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE);
        return 0;
    }
    case WM_DISPLAYCHANGE: {
        if (window) {
            discardPanelTarget();
            UINT newDpi = GetDpiForWindow(w);
            if (newDpi >= 96)
                dpi = newDpi;
            fonts();
            fitWindowHeight();
            layout();
            RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE);
        }
        return 0;
    }
    case WM_TIMER:
        return handlePanelTimer(w, a);
    case WM_DESTROY:
        RemovePropW(w, L"TailRemote.ApiPort");
        for (UINT_PTR tid : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 11u, 12u, 13u, 14u})
            KillTimer(w, tid);
        if (portWindow && IsWindow(portWindow))
            DestroyWindow(portWindow);
        if (vddWindow && IsWindow(vddWindow))
            DestroyWindow(vddWindow);
        if (tooltipHwnd && IsWindow(tooltipHwnd))
            DestroyWindow(tooltipHwnd);
        tooltipHwnd = nullptr;
        discardPanelTarget();
        detachPanelUia(w);
        window = nullptr;
        resetRenderCache();
        PostQuitMessage(0);
        return 0;
    }
    if (msg >= WM_APP)
        return handlePanelAppMessage(w, msg, a, b);
    return DefWindowProcW(w, msg, a, b);
}
} // namespace panel_ui

using namespace panel_ui;

namespace tv {
int runPanel(HINSTANCE instance, std::wstring_view argStr, int show) {
    if (argStr.find(L"--check-updates-silent") != std::wstring_view::npos)
        startupSilentCheck = true;
    else if (argStr.find(L"--check-updates") != std::wstring_view::npos)
        startupManualCheck = true;
    else if (argStr.find(L"--show-vdd-guide") != std::wstring_view::npos)
        startupShowVddGuide = true;

    std::wstring mutexName = panel::isIsolated()
        ? (L"Local\\TailRemote.NativePanel." + std::to_wstring(panel::apiPort()))
        : L"Local\\TailRemote.NativePanel";
    HANDLE mutex = CreateMutexW(nullptr, FALSE, mutexName.c_str());
    if (!mutex)
        return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!panel::isIsolated()) {
            if (auto existing = FindWindowW(mainClass, nullptr)) {
                ShowWindow(existing, IsIconic(existing) ? SW_RESTORE : SW_SHOW);
                SetForegroundWindow(existing);
                if (startupManualCheck)
                    PostMessageW(existing, triggerManualUpdateCheck, 0, 0);
                else if (startupSilentCheck)
                    PostMessageW(existing, triggerSilentUpdateCheck, 0, 0);
            }
        }
        CloseHandle(mutex);
        return 0;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX cc{sizeof cc, ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&cc);
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = instance;
    wc.lpszClassName = mainClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    RegisterClassW(&wc);
    wc.lpfnWndProc = portProc;
    wc.lpszClassName = portClass;
    RegisterClassW(&wc);
    wc.lpfnWndProc = vddProc;
    wc.lpszClassName = vddClass;
    RegisterClassW(&wc);
    dpi = GetDpiForSystem();
    readScale();
    int frameX = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
    int frameY = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
    int initW = px(kDefaultW) + frameX * 2;
    int initH = px(kMinH) + frameY;
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    auto w = CreateWindowExW(
        0, mainClass, L"TailRemote",
        WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, std::min<int>(initW, work.right - work.left),
        std::min<int>(initH, work.bottom - work.top), nullptr, nullptr, instance, nullptr);
    if (!w) {
        CoUninitialize();
        CloseHandle(mutex);
        return 1;
    }
    int actualDpi = GetDpiForWindow(w);
    if (actualDpi && actualDpi != dpi) {
        dpi = actualDpi;
        int fx = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        int fy = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        MONITORINFO mi{sizeof mi};
        if (GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi))
            work = mi.rcWork;
        int correctedW = std::min<int>(px(kDefaultW) + fx * 2, work.right - work.left);
        int correctedH = std::min<int>(px(kMinH) + fy, work.bottom - work.top);
        SetWindowPos(w, nullptr, 0, 0, correctedW, correctedH, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOZORDER);
        fonts();
    } else {
        SetWindowPos(w, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    }
    fitWindowHeight();
    layout();
    ShowWindow(w, show);
    UpdateWindow(w);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (portWindow && (msg.hwnd == portWindow || IsChild(portWindow, msg.hwnd))) {
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
                DestroyWindow(portWindow);
                continue;
            }
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
                applyPortFromPopover();
                continue;
            }
        }
        if (vddWindow && (msg.hwnd == vddWindow || IsChild(vddWindow, msg.hwnd)) &&
            msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE && !vddBusy) {
            DestroyWindow(vddWindow);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_F5) {
            refresh();
            beginDiscovery();
            continue;
        }
        if (!(portWindow && IsDialogMessageW(portWindow, &msg)) &&
            !(vddWindow && IsDialogMessageW(vddWindow, &msg))) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    releaseRenderResources();
    CoUninitialize();
    CloseHandle(mutex);
    return 0;
}
} // namespace tv
