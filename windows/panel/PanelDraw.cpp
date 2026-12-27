#include "PanelState.h"

namespace panel_ui {

static void drawControl(int id) {
    const auto &control = controls[id];
    if (!control.visible) return;
    const RECT r = control.rect;
    if (control.scrollable && (r.bottom <= px(kHeaderH) || r.top >= px(height - kFooterH))) return;
    auto *rt = theme.panelRT.Get();
    rt->SetTransform(D2D1::Matrix3x2F::Translation(float(r.left), float(r.top)));
    const int bw = r.right - r.left, bh = r.bottom - r.top;
    bool enabled = control.enabled;
    bool hot = (hovered == id) && enabled;
    bool pressed = (pressedControl == id) && hot;

    if (id == SectionLabel || id == HostLabel || id == HintLabel ||
        id == DirectTitle || id == DirectSubtitle || id == NoInterface ||
        id == PeersTitle || id == EmptyLabel) {
        IDWriteTextFormat *fmt = id == HostLabel || id == DirectTitle         ? fmtHost.Get()
                                 : id == SectionLabel || id == PeersTitle    ? fmtMedium.Get()
                                 : id == DirectSubtitle || id == NoInterface ? fmtSmall.Get()
                                                                                        : fmtRegular.Get();
        bool isErrHint = (id == HintLabel && model.url.empty() && !model.networkError.empty()) ||
                         (id == DirectSubtitle && !model.directError.empty());
        COLORREF col = id == HostLabel || id == DirectTitle ? ink
                       : isErrHint                                                         ? warnOrange
                                                                                           : muted;
        bool wrapHint = (id == HintLabel && bh > px(22));
        drawText(controls[id].text, fmt, 0.0f, 0.0f, float(bw), float(bh), col,
                 DWRITE_TEXT_ALIGNMENT_LEADING, false, wrapHint);
    } else if (id == TabTailscale || id == TabDirect) {
        bool isTs = (id == TabTailscale);
        bool selected = (isTs && shareTab == ShareTab::Tailscale) || (!isTs && shareTab == ShareTab::Direct);
        bool active = isTs ? (!model.url.empty() && model.networkError.empty())
                           : (model.directEnabled && model.directError.empty());
        if (!selected && hot) {
            fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(6.0f), btnHover, line, 0.0f, 0.0f);
        }
        std::wstring label = isTs ? L"Tailscale" : L"LAN / VPN";
        auto *tf = selected ? fmtTabSemiBold.Get() : fmtTabMedium.Get();
        float tw = measureTextWidth(label, tf);
        float dotD = pxf(6.0f);
        float gap = pxf(5.0f);
        float totalW = dotD + gap + tw;
        float startX = std::max(pxf(4.0f), (float(bw) - totalW) * 0.5f);
        auto dotBr = active ? makeBrush(good) : makeBrush(muted, 0.35f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(startX + dotD * 0.5f, float(bh) * 0.5f),
                                         dotD * 0.5f, dotD * 0.5f),
                           dotBr.Get());
        drawText(label, tf, startX + dotD + gap, 0.0f, float(bw) - (startX + dotD + gap), float(bh),
                 selected ? ink : muted);
    } else if (id == DirToggle) {
        drawToggleSwitch(0.0f, 0.0f, float(bw), float(bh), toggleAnim, hot, enabled);
    } else if (id == DirPortPill) {
        auto text = controls[DirPortPill].text;
        auto *tf = fmtMono ? fmtMono.Get() : fmtSmall.Get();
        float tw = measureTextWidth(text, tf);
        float pillW = std::min(float(bw), tw + pxf(14.0f));
        float pillH = float(bh) - pxf(1.0f);
        COLORREF fill = pressed ? tint : hot ? btnHover : segTrack;
        fillRoundRect(0.0f, pxf(0.5f), pillW, pillH, pillH * 0.5f, fill, line, hot ? 0.9f : 0.0f, 1.0f);
        drawText(text, tf, 0.0f, 0.0f, pillW, float(bh), hot ? ink : muted, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (id == DirAddrCombo) {
        COLORREF fill = !enabled ? bg : pressed ? tint : hot ? btnHover : (darkMode ? RGB(42, 46, 54) : card);
        COLORREF edge = !enabled ? line : hot ? muted : line;
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), fill, edge, 1.0f, 1.0f);
        drawText(controls[DirAddrCombo].text, fmtRegular.Get(), pxf(10.0f), 0.0f, float(bw) - pxf(28.0f), float(bh),
                 enabled ? ink : muted);
        // Subtle downward chevron on right
        auto br = makeBrush(muted);
        auto st = roundStroke();
        float sw = std::max(1.25f, pxf(1.35f));
        float cx = float(bw) - pxf(14.0f), cy = float(bh) * 0.5f;
        rt->DrawLine(D2D1::Point2F(cx - pxf(3.4f), cy - pxf(1.6f)), D2D1::Point2F(cx, cy + pxf(2.0f)), br.Get(),
                        sw, st.Get());
        rt->DrawLine(D2D1::Point2F(cx, cy + pxf(2.0f)), D2D1::Point2F(cx + pxf(3.4f), cy - pxf(1.6f)), br.Get(),
                        sw, st.Get());
    } else if (id == TsOpenConsole) {
        COLORREF fill = pressed ? (darkMode ? RGB(48, 64, 92) : RGB(220, 232, 255))
                        : hot   ? (darkMode ? RGB(44, 58, 82) : RGB(228, 238, 255))
                                : tint;
        COLORREF edge = hot ? accent : (darkMode ? RGB(64, 88, 128) : RGB(196, 218, 252));
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(9.0f), fill, edge, 1.0f, 1.0f);
        auto name = controls[id].text;
        float tw = measureTextWidth(name, fmtSemiBold.Get());
        float gap = pxf(6.0f), arrowW = pxf(10.0f);
        float totalW = tw + gap + arrowW;
        float startX = std::max(pxf(10.0f), (float(bw) - totalW) * 0.5f);
        COLORREF fg = hot ? theme.accentHover : accent;
        drawText(name, fmtSemiBold.Get(), startX, 0.0f, tw + pxf(2.0f), float(bh), fg);
        drawArrowUpRight(startX + tw + gap + arrowW * 0.5f, float(bh) * 0.5f, fg);
    } else if (id == TsGetTailscale) {
        COLORREF fg = (hot || pressed) ? theme.accentHover : accent;
        drawText(controls[id].text, fmtRegular.Get(), 0.0f, 0.0f, float(bw), float(bh), fg,
                 DWRITE_TEXT_ALIGNMENT_LEADING, hot || pressed, bh > px(22));
    } else if (id == TsCopyAiBtn || id == DirCopyAiBtn) {
        const bool isCopied = (id == TsCopyAiBtn) ? tsAiCopied : dirAiCopied;
        COLORREF fill = isCopied ? goodPill
                        : pressed ? tint
                        : hot     ? btnHover
                                  : card;
        COLORREF edge = isCopied ? good : (hot ? muted : line);
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), fill, edge, 1.0f, 1.0f);
        auto name = controls[id].text;
        float tw = measureTextWidth(name, fmtSemiBold.Get());
        COLORREF fg = isCopied ? goodText : ink;
        if (isCopied) {
            float gap = pxf(6.0f), iconW = pxf(10.0f);
            float totalW = iconW + gap + tw;
            float startX = std::max(pxf(10.0f), (float(bw) - totalW) * 0.5f);
            drawCheckIcon(startX + iconW * 0.5f, float(bh) * 0.5f, fg);
            drawText(name, fmtSemiBold.Get(), startX + iconW + gap, 0.0f, tw + pxf(2.0f), float(bh), fg);
        } else {
            drawText(name, fmtSemiBold.Get(), pxf(8.0f), 0.0f, float(bw) - pxf(16.0f), float(bh), fg,
                     DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    } else if (id == DirResetBtn) {
        COLORREF fill = !enabled ? bg : pressed ? tint : hot ? btnHover : card;
        COLORREF edge = !enabled ? line : hot ? muted : line;
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), fill, edge, 1.0f, 1.0f);
        drawRotateIcon(float(bw) * 0.5f, float(bh) * 0.5f, enabled ? ink : muted);
    } else if (id == StatusLabel) {
        auto text = controls[StatusLabel].text;
        float tw = measureTextWidth(text, fmtSemiBold.Get());
        float pillW = std::min(float(bw), tw + pxf(34.0f));
        float pillL = 0.0f;
        float pillT = pxf(1.0f), pillH = float(bh) - pxf(2.0f);
        bool ok = (!model.url.empty() || model.directEnabled) && model.displays > 0;
        COLORREF dotCol = ok ? good : muted;
        COLORREF pillBg = highContrast ? bg : ok ? goodPill : tint;
        COLORREF pillFg = highContrast ? ink : ok ? goodText : muted;
        fillRoundRect(pillL, pillT, pillW, pillH, pillH * 0.5f, pillBg, ink, highContrast ? 1.0f : 0.0f,
                      highContrast ? 1.0f : 0.0f);
        float dotR = pxf(3.2f);
        auto dotBr = makeBrush(dotCol);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pillL + pxf(13.5f), float(bh) * 0.5f), dotR, dotR),
                           dotBr.Get());
        drawText(text, fmtSemiBold.Get(), pillL + pxf(22.0f), 0.0f, pillW - pxf(28.0f), float(bh), pillFg);
    } else if (id == SettingsBtn) {
        if (hot || pressed) {
            COLORREF fill = pressed ? tint : btnHover;
            fillRoundRect(pxf(1.0f), pxf(1.0f), float(bw) - pxf(2.0f), float(bh) - pxf(2.0f), pxf(6.0f), fill, fill,
                          0.0f, 0.0f);
        }
        drawGearIcon(float(bw) * 0.5f, float(bh) * 0.5f, hot ? ink : muted);
    } else if (id == WinMinBtn || id == WinCloseBtn) {
        bool isClose = (id == WinCloseBtn);
        if (hot || pressed) {
            COLORREF fill = isClose ? (pressed ? RGB(196, 43, 40) : RGB(224, 62, 58))
                                    : (pressed ? tint : btnHover);
            fillRoundRect(pxf(1.0f), pxf(1.0f), float(bw) - pxf(2.0f), float(bh) - pxf(2.0f), pxf(6.0f), fill, fill,
                          0.0f, 0.0f);
        }
        COLORREF glyphCol = (isClose && (hot || pressed)) ? RGB(255, 255, 255) : (hot ? ink : muted);
        auto br = makeBrush(glyphCol);
        auto st = roundStroke();
        float sw = std::max(1.2f, pxf(1.25f));
        float cx = float(bw) * 0.5f, cy = float(bh) * 0.5f;
        if (isClose) {
            float r = pxf(4.4f);
            rt->DrawLine(D2D1::Point2F(cx - r, cy - r), D2D1::Point2F(cx + r, cy + r), br.Get(), sw, st.Get());
            rt->DrawLine(D2D1::Point2F(cx + r, cy - r), D2D1::Point2F(cx - r, cy + r), br.Get(), sw, st.Get());
        } else {
            float r = pxf(4.8f);
            rt->DrawLine(D2D1::Point2F(cx - r, cy), D2D1::Point2F(cx + r, cy), br.Get(), sw, st.Get());
        }
    } else if (id == FooterVersion) {
        const bool isInFlight = dialogs.updateApplyBusy || model.updateState == "downloading" ||
                                model.updateState == "verifying" || model.updateState == "installing";
        const bool hasAvailable = !isInFlight && (model.updateState == "available" || model.updateState == "error");
        if (isInFlight) {
            bool det = (model.updateState == "downloading");
            drawUpdateProgressRing(float(bw) * 0.5f, float(bh) * 0.5f, pxf(7.0f), det,
                                   static_cast<float>(model.updateProgress), dialogs.updateSpinAngle,
                                   muted, accent);
        } else if (hasAvailable) {
            if (hot || pressed) {
                auto hbr = makeBrush(accent, pressed ? 0.20f : 0.12f);
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(0.0f, pxf(1.0f), float(bw), float(bh) - pxf(1.0f)), pxf(6.0f), pxf(6.0f)),
                    hbr.Get());
            }
            COLORREF circleCol = (model.updateState == "error") ? warnOrange : accent;
            drawUpdateArrowCircle(float(bw) * 0.5f, float(bh) * 0.5f, pxf(8.0f), circleCol, accentText);
        } else {
            if (hot || pressed) {
                fillRoundRect(0.0f, pxf(1.0f), float(bw), float(bh) - pxf(2.0f), pxf(6.0f), pressed ? tint : btnHover,
                              line, 0.0f, 0.0f);
            }
            auto *tf = fmtMono ? fmtMono.Get() : fmtSmall.Get();
            drawText(controls[FooterVersion].text, tf, pxf(6.0f), 0.0f, float(bw) - pxf(12.0f), float(bh), hot ? ink : muted);
        }
    } else if (id == Login || id == RemoteUnlock) {
        bool checked = id == Login ? model.login : model.remoteUnlock;
        float cbSize = pxf(15.0f);
        float cbY = (float(bh) - cbSize) * 0.5f;
        drawCheckbox(pxf(2.0f), cbY, cbSize, checked, hot, enabled);
        drawText(controls[id].text, fmtRegular.Get(), cbSize + pxf(8.0f), 0.0f,
                 float(bw) - cbSize - pxf(8.0f), float(bh), enabled ? muted : line);
    } else if (id >= FirstPeer) {
        size_t index = id - FirstPeer;
        if (hot || pressed)
            fillRoundRect(0, 0, float(bw), float(bh), pxf(12), pressed ? tint : rowHover, line, 0, 0);
        if (index > 0) {
            auto dbr = makeBrush(dividerLine);
            rt->DrawLine(D2D1::Point2F(pxf(60.0f), 0.5f), D2D1::Point2F(float(bw) - pxf(14.0f), 0.5f),
                            dbr.Get(), 1.0f);
        }
        const auto &peer = peers[index];
        const bool isOffline = !peer.available;
        const bool isControlling = !isOffline && !stalePeers && peerIsControlling(peer);
        const bool isViewing = !isOffline && !stalePeers && peer.viewing && !isControlling;
        const bool isCopied = !copiedPeerDns.empty() && copiedPeerDns == peer.dns;
        const std::wstring fbKey = peerFeedbackKey(peer);
        const auto fbIt = peerWakeFeedback.find(fbKey);
        const bool hasWakeFeedback = isOffline && fbIt != peerWakeFeedback.end() && GetTickCount64() < fbIt->second.expiresAt;
        const bool hasAction = !isOffline || peer.canWake;
        auto connectLabel = hasAction ? peerActionLabel(peer) : std::wstring();
        float labelW = hasAction ? measureTextWidth(connectLabel, fmtSemiBold.Get()) : 0.0f;
        float btnW = peerActionButtonWidth(bw);
        float btnH = pxf(28.0f);
        float btnX = float(bw) - pxf(15.0f) - btnW, btnY = (float(bh) - btnH) * 0.5f;
        float textRight = hasAction ? btnX : (float(bw) - pxf(15.0f));

        float iconSize = pxf(34.0f);
        float iconY = (float(bh) - iconSize) * 0.5f;
        drawLaptopTile(pxf(14.0f), iconY, iconSize, iconSize, pxf(9.0f), isOffline, peer.deviceType == "desktop");
        float nameW = std::max(pxf(60.0f), textRight - pxf(72.0f));
        drawText(peer.name, fmtPeer.Get(), pxf(60.0f), pxf(8.0f), nameW, pxf(22.0f), ink);
        if (isCopied) {
            drawText(T(tv::i18n::Key::BtnCopied), fmtSmall.Get(),
                     pxf(60.0f), pxf(29.0f), std::max(pxf(50.0f), textRight - pxf(72.0f)), pxf(18.0f), good);
        } else if (hasWakeFeedback) {
            float dotR = pxf(3.0f);
            COLORREF fbColor = fbIt->second.isError ? warnOrange : good;
            auto dotBr = makeBrush(fbColor);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pxf(63.0f), pxf(38.0f)), dotR, dotR), dotBr.Get());
            drawText(fbIt->second.text, fmtSmall.Get(),
                     pxf(71.0f), pxf(29.0f), std::max(pxf(50.0f), textRight - pxf(83.0f)), pxf(18.0f), fbColor);
        } else if (isOffline) {
            float dotR = pxf(3.0f);
            auto dotBr = makeBrush(muted);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pxf(63.0f), pxf(38.0f)), dotR, dotR), dotBr.Get());
            drawText(formatOfflineSubtitle(peer), fmtSmall.Get(),
                     pxf(71.0f), pxf(29.0f), std::max(pxf(50.0f), textRight - pxf(83.0f)), pxf(18.0f), muted);
        } else if (stalePeers) {
            float dotR = pxf(3.0f);
            auto dotBr = makeBrush(muted);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pxf(63.0f), pxf(38.0f)), dotR, dotR), dotBr.Get());
            drawText(T(tv::i18n::Key::DeviceLastSeenOnline), fmtSmall.Get(),
                     pxf(71.0f), pxf(29.0f), std::max(pxf(50.0f), btnX - pxf(83.0f)), pxf(18.0f), muted);
        } else if (isControlling) {
            float dotR = pxf(3.0f);
            auto dotBr = makeBrush(accent);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pxf(63.0f), pxf(38.0f)), dotR, dotR), dotBr.Get());
            drawText(T(tv::i18n::Key::DeviceControlling), fmtSmall.Get(),
                     pxf(71.0f), pxf(29.0f), std::max(pxf(50.0f), textRight - pxf(83.0f)), pxf(18.0f), muted);
        } else {
            std::string relayRegion;
            const bool isRelayed = peerRelayInfo(peer, relayRegion);
            const int activeBars = peer.latencyMs
                ? (*peer.latencyMs < 60 ? 3 : (*peer.latencyMs < 150 ? 2 : 1))
                : (isRelayed ? 2 : 3);
            auto activeBr = makeBrush(isRelayed ? warnOrange : good, 1.0f);
            auto inactiveBr = makeBrush(ink, 0.18f);
            const float barW = pxf(2.5f);
            const float barGap = pxf(1.5f);
            const float barR = pxf(1.0f);
            const float baseX = pxf(60.0f);
            const float baseBottom = pxf(43.0f);
            for (int b = 0; b < 3; ++b) {
                float barH = pxf(4.0f + float(b) * 3.0f);
                float bx = baseX + float(b) * (barW + barGap);
                D2D1_ROUNDED_RECT rr{D2D1::RectF(bx, baseBottom - barH, bx + barW, baseBottom), barR, barR};
                rt->FillRoundedRectangle(rr, b < activeBars ? activeBr.Get() : inactiveBr.Get());
            }
            std::string relayTag;
            std::wstring sub = peerRelaySubtitle(peer, relayTag);
            const float subX = baseX + 3.0f * barW + 2.0f * barGap + pxf(5.0f);
            if (isRelayed) {
                const float iconR = pxf(5.5f);
                const float iconGap = pxf(4.5f);
                const float maxSubW = std::max(pxf(40.0f), btnX - subX - iconGap - iconR * 2.0f - pxf(10.0f));
                const float textW = std::min(measureTextWidth(sub, fmtSmall.Get()), maxSubW);
                drawText(sub, fmtSmall.Get(), subX, pxf(29.0f), maxSubW, pxf(18.0f), warnOrange);
                const float cx = subX + textW + iconGap + iconR;
                const float cy = pxf(38.0f);
                auto ringBr = makeBrush(warnOrange, 0.85f);
                auto qBr = makeBrush(warnOrange, 0.95f);
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), iconR, iconR), ringBr.Get(), pxf(1.0f));
                ComPtr<ID2D1PathGeometry> qGeom;
                if (theme.d2dFactory && SUCCEEDED(theme.d2dFactory->CreatePathGeometry(&qGeom))) {
                    ComPtr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(qGeom->Open(&sink))) {
                        sink->BeginFigure(D2D1::Point2F(cx - pxf(1.45f), cy - pxf(1.75f)), D2D1_FIGURE_BEGIN_HOLLOW);
                        sink->AddBezier(D2D1::BezierSegment(
                            D2D1::Point2F(cx - pxf(1.45f), cy - pxf(3.2f)),
                            D2D1::Point2F(cx + pxf(1.55f), cy - pxf(3.2f)),
                            D2D1::Point2F(cx + pxf(1.55f), cy - pxf(1.65f))));
                        sink->AddBezier(D2D1::BezierSegment(
                            D2D1::Point2F(cx + pxf(1.55f), cy - pxf(0.6f)),
                            D2D1::Point2F(cx, cy - pxf(0.55f)),
                            D2D1::Point2F(cx, cy + pxf(0.45f))));
                        sink->EndFigure(D2D1_FIGURE_END_OPEN);
                        sink->Close();
                        auto st = roundStroke();
                        rt->DrawGeometry(qGeom.Get(), qBr.Get(), pxf(1.1f), st.Get());
                    }
                }
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + pxf(2.55f)), pxf(0.68f), pxf(0.68f)), qBr.Get());
            } else {
                drawText(sub, fmtSmall.Get(), subX, pxf(29.0f),
                         std::max(pxf(50.0f), btnX - subX - pxf(12.0f)), pxf(18.0f), isViewing ? good : muted);
            }
        }

        if (hasAction) {
            const bool isConnecting = isOffline ? (wakingPeers.count(fbKey) != 0) : isPeerConnecting(peers[index].dns);
            const bool secondaryBtn = isViewing || isOffline;
            COLORREF btnFg = secondaryBtn ? ink : accentText;
            if (secondaryBtn) {
                COLORREF pillBg = pressed ? (darkMode ? RGB(54, 58, 66) : RGB(230, 232, 238))
                                : hot     ? btnHover
                                          : (darkMode ? RGB(42, 46, 54) : RGB(244, 245, 248));
                COLORREF pillEdge = hot ? muted : line;
                fillRoundRect(btnX, btnY, btnW, btnH, pxf(8.0f), pillBg, pillEdge, 1.0f, 1.0f);
            } else {
                ensureShadows();
                drawNineSliceShadow(compactGlowBmp.Get(), btnX, btnY, btnW, btnH, px(8), std::max(3, px(4)), pxf(1.5f));
                COLORREF topC = isConnecting ? RGB(82, 134, 222)
                              : pressed      ? RGB(32, 96, 212)
                              : hot          ? RGB(48, 120, 242)
                                             : RGB(45, 117, 240);
                COLORREF botC = isConnecting ? RGB(96, 148, 232)
                              : pressed      ? RGB(40, 106, 224)
                              : hot          ? RGB(66, 138, 252)
                                             : RGB(58, 130, 246);
                fillGradientButton(btnX, btnY, btnW, btnH, pxf(8.0f), topC, botC, (pressed || isConnecting) ? 0.08f : 0.16f);
            }
            if (isConnecting) {
                const std::wstring dots = L"\u00B7\u00B7\u00B7";
                float dotsW = measureTextWidth(dots, fmtSemiBold.Get());
                drawText(dots, fmtSemiBold.Get(), btnX + (btnW - dotsW) * 0.5f, btnY, dotsW + pxf(2.0f), btnH, btnFg);
            } else {
                float startX = btnX + (btnW - labelW) * 0.5f;
                drawText(connectLabel, fmtSemiBold.Get(), startX, btnY, labelW + pxf(2.0f), btnH, btnFg);
            }
        }
    } else {
        bool primary = (id == Copy || id == DirCopyBtn);
        const QrCode *qrToDraw =
            (id == QR && qr && !compact()) ? &*qr
            : (id == DirQrBtn && directQr)         ? &*directQr
                                                           : nullptr;
        if (qrToDraw) {
            int n = qrToDraw->getSize();
            if (n > 0) {
                if (darkMode) {
                    fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), RGB(255, 255, 255),
                                  RGB(255, 255, 255), 0.0f, 0.0f);
                }
                const float inset = darkMode ? pxf(4.0f) : 0.0f;
                const float avail = std::max(1.0f, float(std::min<int>(bw, bh)) - inset * 2.0f);
                const float mod = avail / float(n);
                const float qx = (float(bw) - avail) * 0.5f;
                const float qy = (float(bh) - avail) * 0.5f;
                auto blk = makeBrush(RGB(18, 20, 24));
                const bool customFinders = (n >= 21);
                auto isFinder = [n](int x, int y) {
                    return (x < 7 && y < 7) || (x >= n - 7 && y < 7) || (x < 7 && y >= n - 7);
                };
                ComPtr<ID2D1RoundedRectangleGeometry> clipGeom;
                ComPtr<ID2D1Layer> clipLayer;
                bool pushedClip = false;
                if (theme.d2dFactory &&
                    SUCCEEDED(theme.d2dFactory->CreateRoundedRectangleGeometry(
                        D2D1::RoundedRect(D2D1::RectF(qx, qy, qx + avail, qy + avail), 2.5f * mod, 2.5f * mod),
                        &clipGeom)) &&
                    SUCCEEDED(rt->CreateLayer(nullptr, &clipLayer))) {
                    rt->PushLayer(D2D1::LayerParameters(D2D1::RectF(qx, qy, qx + avail, qy + avail), clipGeom.Get()),
                                  clipLayer.Get());
                    pushedClip = true;
                }
                rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                const float pad = 0.2f;
                for (int j = 0; j < n; ++j)
                    for (int i = 0; i < n; ++i) {
                        if (customFinders && isFinder(i, j))
                            continue;
                        if (qrToDraw->getModule(i, j)) {
                            rt->FillRectangle(
                                D2D1::RectF(qx + float(i) * mod - pad, qy + float(j) * mod - pad,
                                            qx + float(i + 1) * mod + pad, qy + float(j + 1) * mod + pad),
                                blk.Get());
                        }
                    }
                if (customFinders && theme.d2dFactory) {
                    enum class OuterCorner { TopLeft, TopRight, BottomLeft };
                    auto makeOneCornerPath = [&](float l, float t, float r, float b, OuterCorner corner,
                                                 float rad) -> ComPtr<ID2D1PathGeometry> {
                        ComPtr<ID2D1PathGeometry> geom;
                        if (FAILED(theme.d2dFactory->CreatePathGeometry(&geom)))
                            return nullptr;
                        ComPtr<ID2D1GeometrySink> sink;
                        if (FAILED(geom->Open(&sink)))
                            return nullptr;
                        D2D1_SIZE_F arcSize = D2D1::SizeF(rad, rad);
                        if (corner == OuterCorner::TopLeft) {
                            sink->BeginFigure(D2D1::Point2F(l + rad, t), D2D1_FIGURE_BEGIN_FILLED);
                            sink->AddLine(D2D1::Point2F(r, t));
                            sink->AddLine(D2D1::Point2F(r, b));
                            sink->AddLine(D2D1::Point2F(l, b));
                            sink->AddLine(D2D1::Point2F(l, t + rad));
                            sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(l + rad, t), arcSize, 0.0f,
                                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                        } else if (corner == OuterCorner::TopRight) {
                            sink->BeginFigure(D2D1::Point2F(l, t), D2D1_FIGURE_BEGIN_FILLED);
                            sink->AddLine(D2D1::Point2F(r - rad, t));
                            sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(r, t + rad), arcSize, 0.0f,
                                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                            sink->AddLine(D2D1::Point2F(r, b));
                            sink->AddLine(D2D1::Point2F(l, b));
                        } else {
                            sink->BeginFigure(D2D1::Point2F(l, t), D2D1_FIGURE_BEGIN_FILLED);
                            sink->AddLine(D2D1::Point2F(r, t));
                            sink->AddLine(D2D1::Point2F(r, b));
                            sink->AddLine(D2D1::Point2F(l + rad, b));
                            sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(l, b - rad), arcSize, 0.0f,
                                                          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                        }
                        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                        sink->Close();
                        return geom;
                    };
                    ComPtr<ID2D1StrokeStyle> miterStyle;
                    theme.d2dFactory->CreateStrokeStyle(
                        D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
                                                    D2D1_LINE_JOIN_MITER, 10.0f),
                        nullptr, 0, &miterStyle);
                    struct FinderSpec {
                        int fx, fy;
                        OuterCorner corner;
                    };
                    const FinderSpec finders[3] = {
                        {0, 0, OuterCorner::TopLeft},
                        {n - 7, 0, OuterCorner::TopRight},
                        {0, n - 7, OuterCorner::BottomLeft},
                    };
                    for (const auto &f : finders) {
                        const float bx = qx + float(f.fx) * mod;
                        const float by = qy + float(f.fy) * mod;
                        if (auto ring = makeOneCornerPath(bx + 0.5f * mod, by + 0.5f * mod, bx + 6.5f * mod,
                                                          by + 6.5f * mod, f.corner, 2.0f * mod)) {
                            rt->DrawGeometry(ring.Get(), blk.Get(), mod, miterStyle.Get());
                        }
                        if (auto core = makeOneCornerPath(bx + 2.0f * mod, by + 2.0f * mod, bx + 5.0f * mod,
                                                          by + 5.0f * mod, f.corner, 1.0f * mod)) {
                            rt->FillGeometry(core.Get(), blk.Get());
                        }
                    }
                }
                if (pushedClip) {
                    rt->PopLayer();
                }
            }
        } else {
            auto name = controls[id].text;
            bool copied = (id == Copy && tsCopied) || (id == DirCopyBtn && directCopied);
            COLORREF fg = !enabled ? muted : primary ? accentText : ink;
            if (primary && enabled) {
                ensureShadows();
                drawNineSliceShadow(copied ? greenGlowBmp.Get() : btnGlowBmp.Get(), 0.0f, 0.0f, float(bw), float(bh),
                                    px(9), std::max(3, px(5)), pxf(1.5f));
                COLORREF topC = copied   ? RGB(36, 162, 76)
                              : pressed  ? RGB(32, 96, 212)
                              : hot      ? RGB(48, 120, 242)
                                         : RGB(45, 117, 240);
                COLORREF botC = copied   ? RGB(54, 188, 96)
                              : pressed  ? RGB(40, 106, 224)
                              : hot      ? RGB(66, 138, 252)
                                         : RGB(58, 130, 246);
                fillGradientButton(0.0f, 0.0f, float(bw), float(bh), pxf(9.0f), topC, botC, pressed ? 0.08f : 0.16f);
            } else {
                COLORREF fill = !enabled ? bg : pressed ? tint : hot ? btnHover : card;
                COLORREF edge = !enabled ? line : hot ? muted : line;
                fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(9.0f), fill, edge, 1.0f, 1.0f);
            }
            if (primary) {
                float tw = measureTextWidth(name, fmtSemiBold.Get());
                float iconW = pxf(14.0f), gap = pxf(6.0f);
                float totalW = iconW + gap + tw;
                float startX = std::max(pxf(10.0f), (float(bw) - totalW) * 0.5f);
                if (copied)
                    drawCheckIcon(startX + iconW * 0.5f, float(bh) * 0.5f, fg);
                else
                    drawLinkIcon(startX + iconW * 0.5f, float(bh) * 0.5f, fg);
                drawText(name, fmtSemiBold.Get(), startX + iconW + gap, 0.0f, float(bw) - (startX + iconW + gap) - pxf(6.0f),
                         float(bh), fg);
            } else {
                drawText(name, fmtSemiBold.Get(), 0.0f, 0.0f, float(bw), float(bh), fg,
                         DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }

    if (keyboardFocus && id == focused && GetFocus() == window) {
        auto brush = makeBrush(accent);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(1, 1, float(bw)-1, float(bh)-1), px(5), px(5)),
                                 brush.Get(), pxf(2));
    }
}

void discardPanelTarget() {
    cardShadowBmp.Reset();
    btnGlowBmp.Reset();
    greenGlowBmp.Reset();
    compactGlowBmp.Reset();
    theme.panelRT.Reset();
    if (theme.panelDC) {
        if (theme.panelOldBitmap)
            SelectObject(theme.panelDC, theme.panelOldBitmap);
        if (theme.panelBitmap)
            DeleteObject(theme.panelBitmap);
        DeleteDC(theme.panelDC);
    }
    theme.panelDC = nullptr;
    theme.panelBitmap = nullptr;
    theme.panelOldBitmap = nullptr;
    theme.panelSize = {};
}

static bool preparePanelBuffer(HDC dc, const RECT &client) {
    if (client.right <= 0 || client.bottom <= 0 || !theme.d2dFactory)
        return false;
    if (theme.panelRT && theme.panelSize.cx == client.right && theme.panelSize.cy == client.bottom)
        return true;
    if (!theme.panelDC)
        theme.panelDC = CreateCompatibleDC(dc);
    if (!theme.panelDC)
        return false;
    if (theme.panelSize.cx != client.right || theme.panelSize.cy != client.bottom) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = client.right;
        info.bmiHeader.biHeight = -client.bottom;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void *bits = nullptr;
        HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap)
            return false;
        auto old = SelectObject(theme.panelDC, bitmap);
        if (!old || old == HGDI_ERROR) {
            DeleteObject(bitmap);
            return false;
        }
        if (theme.panelBitmap)
            DeleteObject(theme.panelBitmap);
        else
            theme.panelOldBitmap = old;
        theme.panelBitmap = bitmap;
        theme.panelSize = {client.right, client.bottom};
    }
    if (!theme.panelRT) {
        auto props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96, 96);
        if (FAILED(theme.d2dFactory->CreateDCRenderTarget(&props, &theme.panelRT)))
            return false;
        theme.drawingPanel = true;
        applyTextRenderingParams();
        theme.drawingPanel = false;
    }
    if (FAILED(theme.panelRT->BindDC(theme.panelDC, &client))) {
        discardPanelTarget();
        return false;
    }
    return true;
}

void paint() {
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(window, &ps);
    RECT client{};
    GetClientRect(window, &client);
    if (preparePanelBuffer(dc, client)) {
        auto *rt = theme.panelRT.Get();
        theme.drawingPanel = true;
        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->Clear(d2dColor(bg));
        float topY = float(px(kHeaderH)), botY = float(px(height - kFooterH));
        rt->PushAxisAlignedClip(D2D1::RectF(0, topY, float(client.right), botY), D2D1_ANTIALIAS_MODE_ALIASED);
        rt->SetTransform(D2D1::Matrix3x2F::Translation(0, float(-scrollY)));
        ensureShadows();

        // Share This PC card with smooth animated height & Gaussian soft shadow
        float cardTopF = 82.0f;
        float cardH = currentCardH;
        float borderAlpha = highContrast ? 1.0f : darkMode ? 0.72f : 1.0f;
        drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(cardTopF), pxf(float(width - 40)), pxf(cardH),
                            px(14), std::max(4, px(7)), pxf(2.0f));
        fillRoundRect(pxf(20.0f), pxf(cardTopF), pxf(float(width - 40)), pxf(cardH), pxf(14.0f), card, line,
                      borderAlpha);
        if (shareTab == ShareTab::Tailscale) {
            drawLaptopTile(pxf(36.0f), pxf(cardTopF + 15.0f), pxf(40.0f), pxf(40.0f), pxf(10.0f), false,
                           model.deviceType == "desktop");
        } else if (model.directEnabled && cardH >= 120.0f) {
            auto divBr = makeBrush(dividerLine);
            const float divY = cardTopF + (model.directError.empty() ? 61.0f : 103.0f);
            rt->DrawLine(D2D1::Point2F(pxf(36.0f), pxf(divY)),
                            D2D1::Point2F(pxf(float(width - 36)), pxf(divY)), divBr.Get(), 1.0f);
        }

        // My Devices grouped inset card with true Gaussian soft shadow
        drawNineSliceShadow(cardShadowBmp.Get(), pxf(20.0f), pxf(float(deviceTop())), pxf(float(width - 40)),
                            pxf(float(devicesCardHeight())), px(14), std::max(4, px(7)), pxf(2.0f));
        fillRoundRect(pxf(20.0f), pxf(float(deviceTop())), pxf(float(width - 40)),
                      pxf(float(devicesCardHeight())), pxf(14.0f), card, line, borderAlpha);

        drawControl(SectionLabel);
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->PushAxisAlignedClip(D2D1::RectF(0, float(px(82)-scrollY), float(client.right),
                                            pxf(82 + cardH)-scrollY), D2D1_ANTIALIAS_MODE_ALIASED);
        for (int id : {HostLabel, HintLabel, Copy, QR, TsOpenConsole, TsGetTailscale, TsCopyAiBtn, DirectTitle, DirToggle,
                       DirectSubtitle, DirCopyAiBtn, DirPortPill, DirAddrCombo, NoInterface, DirCopyBtn, DirResetBtn,
                       DirQrBtn})
            drawControl(id);
        rt->PopAxisAlignedClip();
        drawControl(PeersTitle);
        drawControl(EmptyLabel);
        for (int id = FirstPeer; id < int(controls.size()); ++id) drawControl(id);
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        // Thin Direct2D overlay pill scrollbar on right edge when middle content overflows
        int maxSc = maxContentScroll();
        if (maxSc > 0) {
            float viewH = botY - topY;
            float totalH = pxf(float(totalContentHeight()));
            float trackPad = pxf(6.0f);
            float trackH = std::max(pxf(18.0f), viewH - trackPad * 2.0f);
            float thumbH = std::max(pxf(26.0f), trackH * (viewH / totalH));
            float thumbTop = topY + trackPad + (float(scrollY) / float(maxSc)) * (trackH - thumbH);
            float barW = pxf(4.5f);
            float barX = pxf(float(width)) - pxf(9.0f);
            auto sbr = makeBrush(muted, 0.36f);
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(barX, thumbTop, barX + barW, thumbTop + thumbH), barW * 0.5f, barW * 0.5f),
                sbr.Get());
        }
        rt->PopAxisAlignedClip();

        // Fixed header centered segmented tab track
        const int btnStep = compact() ? 34 : 38;
        const int closeX = width - (compact() ? 38 : 44);
        const int settingsX = closeX - btnStep * 2;
        const float segX = float(std::min((width - 178) / 2, settingsX - 178 - 6));
        fillRoundRect(pxf(segX), pxf(11.0f), pxf(178.0f), pxf(26.0f), pxf(8.0f), segTrack, line,
                      highContrast ? 1.0f : darkMode ? 0.35f : 0.0f, 1.0f);

        // Fixed footer divider
        {
            auto dbr = makeBrush(line);
            float fy = botY + 0.5f;
            rt->DrawLine(D2D1::Point2F(0.0f, fy), D2D1::Point2F(pxf(float(width)), fy), dbr.Get(), 1.0f);
        }

        fillRoundRect(pxf(segX + 2.0f + 88.0f * tabAnim), pxf(13), pxf(86), pxf(22), pxf(6),
                      segSelected, line, highContrast ? 1.f : darkMode ? .85f : .45f);
        for (int id : {StatusLabel, TabTailscale, TabDirect, SettingsBtn, WinMinBtn, WinCloseBtn, FooterVersion, RemoteUnlock, Login})
            drawControl(id);
        const HRESULT endHr = rt->EndDraw();
        if (SUCCEEDED(endHr)) {
            BitBlt(dc, 0, 0, client.right, client.bottom, theme.panelDC, 0, 0, SRCCOPY);
        } else if (endHr == D2DERR_RECREATE_TARGET) {
            discardPanelTarget();
            InvalidateRect(window, nullptr, FALSE);
        }
    }
    theme.drawingPanel = false;
    EndPaint(window, &ps);
}

} // namespace panel_ui
