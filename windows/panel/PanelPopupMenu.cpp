#include "PanelInternal.h"

namespace panel_ui {
namespace {
struct PopupMenuState {
    const std::vector<PopupMenuItem> *items = nullptr;
    std::vector<int> rowTop;
    std::vector<int> rowH;
    int hoverIndex = -1;
    UINT chosen = 0;
    bool closed = false;
    bool tracking = false;
};

int popupHitTest(const PopupMenuState &st, int y) {
    if (!st.items)
        return -1;
    for (size_t i = 0; i < st.items->size(); ++i) {
        if (y >= st.rowTop[i] && y < st.rowTop[i] + st.rowH[i]) {
            const auto &it = (*st.items)[i];
            return (it.id != 0 && !it.disabled) ? int(i) : -1;
        }
    }
    return -1;
}

LRESULT CALLBACK popupMenuProc(HWND w, UINT msg, WPARAM a, LPARAM b) {
    auto *st = reinterpret_cast<PopupMenuState *>(GetWindowLongPtrW(w, GWLP_USERDATA));
    switch (msg) {
    case WM_NCCREATE: {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(b);
        SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(w, &ps);
        RECT rc{};
        GetClientRect(w, &rc);
        int bw = std::max(1L, rc.right - rc.left), bh = std::max(1L, rc.bottom - rc.top);
        ensureD2D();
        if (theme.d2dRT && st && st->items) {
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, bw, bh);
            auto oldBmp = SelectObject(mem, bmp);
            RECT lr{0, 0, bw, bh};
            theme.d2dRT->BindDC(mem, &lr);
            theme.d2dRT->BeginDraw();
            theme.d2dRT->SetTransform(D2D1::Matrix3x2F::Identity());
            theme.d2dRT->Clear(d2dColor(theme.card));

            // Subtle rounded outer border matching Win11 DWM corner clip
            auto borderBr = makeBrush(theme.line, theme.darkMode ? 1.0f : 0.9f);
            float rad = pxf(8.0f);
            theme.d2dRT->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, float(bw) - 0.5f, float(bh) - 0.5f), rad, rad),
                borderBr.Get(), 1.0f);

            const float padX = pxf(5.0f);
            const float checkCx = pxf(18.0f);
            const float textX = pxf(30.0f);
            const float textW = std::max(1.0f, float(bw) - textX - pxf(14.0f));
            for (size_t i = 0; i < st->items->size(); ++i) {
                const auto &it = (*st->items)[i];
                const float y = float(st->rowTop[i]);
                const float h = float(st->rowH[i]);
                if (it.id == 0) {
                    float ly = y + h * 0.5f;
                    auto sepBr = makeBrush(theme.line, theme.darkMode ? 0.9f : 0.75f);
                    theme.d2dRT->DrawLine(D2D1::Point2F(pxf(10.0f), ly), D2D1::Point2F(float(bw) - pxf(10.0f), ly),
                                          sepBr.Get(), 1.0f);
                    continue;
                }
                if (int(i) == st->hoverIndex && !it.disabled) {
                    fillRoundRect(padX, y + pxf(1.0f), float(bw) - padX * 2.0f, h - pxf(2.0f), pxf(6.0f),
                                  theme.btnHover, theme.line, 0.0f, 0.0f);
                }
                if (it.checked) {
                    drawCheckIcon(checkCx, y + h * 0.5f, it.disabled ? theme.muted : theme.accent);
                }
                COLORREF fg = it.disabled ? theme.muted : theme.ink;
                drawText(it.label, theme.fmtRegular.Get(), textX, y, textW, h, fg);
            }

            theme.d2dRT->EndDraw();
            BitBlt(dc, 0, 0, bw, bh, mem, 0, 0, SRCCOPY);
            SelectObject(mem, oldBmp);
            DeleteObject(bmp);
            DeleteDC(mem);
        }
        EndPaint(w, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!st)
            return 0;
        if (!st->tracking) {
            TRACKMOUSEEVENT tme{sizeof tme, TME_LEAVE, w, 0};
            TrackMouseEvent(&tme);
            st->tracking = true;
        }
        int next = popupHitTest(*st, GET_Y_LPARAM(b));
        if (next != st->hoverIndex) {
            st->hoverIndex = next;
            InvalidateRect(w, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (st) {
            st->tracking = false;
            if (st->hoverIndex != -1) {
                st->hoverIndex = -1;
                InvalidateRect(w, nullptr, FALSE);
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (st && st->items) {
            int idx = popupHitTest(*st, GET_Y_LPARAM(b));
            if (idx >= 0) {
                st->chosen = (*st->items)[idx].id;
                st->closed = true;
                DestroyWindow(w);
            }
        }
        return 0;
    case WM_KEYDOWN:
        if (!st || !st->items)
            return 0;
        if (a == VK_ESCAPE) {
            st->closed = true;
            DestroyWindow(w);
            return 0;
        }
        if (a == VK_RETURN && st->hoverIndex >= 0 && st->hoverIndex < int(st->items->size())) {
            const auto &it = (*st->items)[st->hoverIndex];
            if (it.id != 0 && !it.disabled) {
                st->chosen = it.id;
                st->closed = true;
                DestroyWindow(w);
            }
            return 0;
        }
        if (a == VK_DOWN || a == VK_UP) {
            int n = int(st->items->size());
            int dir = (a == VK_DOWN) ? 1 : -1;
            int idx = st->hoverIndex;
            for (int step = 0; step < n; ++step) {
                idx = (idx + dir + n) % n;
                if ((*st->items)[idx].id != 0 && !(*st->items)[idx].disabled) {
                    st->hoverIndex = idx;
                    InvalidateRect(w, nullptr, FALSE);
                    break;
                }
            }
            return 0;
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(a) == WA_INACTIVE && st && !st->closed) {
            st->closed = true;
            DestroyWindow(w);
        }
        return 0;
    case WM_DESTROY:
        if (st)
            st->closed = true;
        return 0;
    }
    return DefWindowProcW(w, msg, a, b);
}
} // namespace

UINT showPopupMenu(HWND owner, int screenX, int screenY, const std::vector<PopupMenuItem> &items) {
    if (items.empty())
        return 0;
    ensureD2D();

    static bool registered = false;
    constexpr wchar_t kPopupClass[] = L"TailRemote.PopupMenu";
    if (!registered) {
        WNDCLASSEXW wc{sizeof wc};
        wc.style = 0;
        wc.lpfnWndProc = popupMenuProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kPopupClass;
        RegisterClassExW(&wc);
        registered = true;
    }

    PopupMenuState st{};
    st.items = &items;
    const int padY = px(5);
    const int itemH = px(28);
    const int sepH = px(9);
    float maxLabelW = 0.0f;
    int y = padY;
    for (const auto &it : items) {
        st.rowTop.push_back(y);
        int h = (it.id == 0) ? sepH : itemH;
        st.rowH.push_back(h);
        y += h;
        if (it.id != 0)
            maxLabelW = std::max(maxLabelW, measureTextWidth(it.label, theme.fmtRegular.Get()));
    }
    int menuW = std::max<int>(px(164), int(std::ceil(maxLabelW)) + px(50));
    int menuH = y + padY;

    POINT pt{screenX, screenY};
    MONITORINFO mi{sizeof mi};
    if (GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi)) {
        screenX = std::clamp<int>(screenX, mi.rcWork.left + 4, std::max<int>(mi.rcWork.left + 4, mi.rcWork.right - menuW - 4));
        if (screenY + menuH > mi.rcWork.bottom - 4)
            screenY = std::max<int>(mi.rcWork.top + 4, screenY - menuH - px(28));
    }

    HWND popup = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kPopupClass, L"",
                                 WS_POPUP | WS_VISIBLE, screenX, screenY, menuW, menuH,
                                 owner, nullptr, GetModuleHandleW(nullptr), &st);
    if (!popup)
        return 0;

    DWORD corner = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(popup, 33, &corner, sizeof corner);
    SetForegroundWindow(popup);
    SetFocus(popup);

    MSG msg{};
    while (!st.closed && IsWindow(popup)) {
        BOOL gm = GetMessageW(&msg, nullptr, 0, 0);
        if (gm == 0) {
            PostQuitMessage(int(msg.wParam));
            break;
        }
        if (gm < 0)
            break;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (IsWindow(popup))
        DestroyWindow(popup);
    return st.chosen;
}

} // namespace panel_ui
