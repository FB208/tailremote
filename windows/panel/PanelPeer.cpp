#include "PanelState.h"

namespace panel_ui {

bool peerRelayInfo(const Peer &peer, std::string &regionOut) {
    regionOut.clear();
    if (stalePeers || peer.networkPath.rfind("relay:", 0) != 0)
        return false;
    auto raw = peer.networkPath.substr(6);
    size_t a = raw.find_first_not_of(" \t\r\n");
    if (a != std::string::npos) {
        size_t b = raw.find_last_not_of(" \t\r\n");
        regionOut = raw.substr(a, b - a + 1);
    }
    return true;
}

static std::optional<int64_t> parseRfc3339FileTimeSec(std::string_view s) {
    if (s.size() < 20 || s[4] != '-' || s[7] != '-' ||
        (s[10] != 'T' && s[10] != 't' && s[10] != ' ') || s[13] != ':' || s[16] != ':')
        return std::nullopt;
    auto num = [&](size_t i, size_t len, int &out) -> bool {
        if (i + len > s.size()) return false;
        int v = 0;
        for (size_t k = 0; k < len; ++k) {
            char c = s[i + k];
            if (c < '0' || c > '9') return false;
            v = v * 10 + (c - '0');
        }
        out = v;
        return true;
    };
    int year = 0, mon = 0, day = 0, hour = 0, min = 0, sec = 0;
    if (!num(0, 4, year) || year < 2000 ||
        !num(5, 2, mon) || mon < 1 || mon > 12 ||
        !num(8, 2, day) || day < 1 || day > 31 ||
        !num(11, 2, hour) || hour < 0 || hour > 23 ||
        !num(14, 2, min) || min < 0 || min > 59 ||
        !num(17, 2, sec) || sec < 0 || sec > 60)
        return std::nullopt;
    size_t idx = 19;
    if (idx < s.size() && s[idx] == '.') {
        ++idx;
        while (idx < s.size() && s[idx] >= '0' && s[idx] <= '9') ++idx;
    }
    int64_t tzOffset = 0;
    if (idx >= s.size()) return std::nullopt;
    if (s[idx] == 'Z' || s[idx] == 'z') {
        ++idx;
    } else if (s[idx] == '+' || s[idx] == '-') {
        int sign = (s[idx] == '+') ? 1 : -1;
        int tzh = 0, tzm = 0;
        if (idx + 6 > s.size() || s[idx + 3] != ':' || !num(idx + 1, 2, tzh) || !num(idx + 4, 2, tzm))
            return std::nullopt;
        tzOffset = int64_t(sign) * (int64_t(tzh) * 3600 + int64_t(tzm) * 60);
        idx += 6;
    } else {
        return std::nullopt;
    }
    if (idx != s.size()) return std::nullopt;
    SYSTEMTIME st{};
    st.wYear = WORD(year);
    st.wMonth = WORD(mon);
    st.wDay = WORD(day);
    st.wHour = WORD(hour);
    st.wMinute = WORD(min);
    st.wSecond = WORD(std::min(sec, 59));
    FILETIME ft{};
    if (!SystemTimeToFileTime(&st, &ft)) return std::nullopt;
    ULARGE_INTEGER uli{};
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    return int64_t(uli.QuadPart / 10000000ULL) - tzOffset;
}

std::wstring formatOfflineSubtitle(const Peer &peer) {
    std::wstring base = T(tv::i18n::Key::DeviceOffline);
    auto parsed = parseRfc3339FileTimeSec(peer.lastSeen);
    if (!parsed) return base;
    FILETIME nowFt{};
    GetSystemTimeAsFileTime(&nowFt);
    ULARGE_INTEGER nowUli{};
    nowUli.LowPart = nowFt.dwLowDateTime;
    nowUli.HighPart = nowFt.dwHighDateTime;
    int64_t nowSec = int64_t(nowUli.QuadPart / 10000000ULL);
    int64_t elapsed = std::max<int64_t>(0, nowSec - *parsed);
    std::wstring rel;
    if (elapsed < 60) {
        rel = T(tv::i18n::Key::TimeJustNow);
    } else if (elapsed < 3600) {
        rel = tv::i18n::format(T(tv::i18n::Key::TimeMinAgoFmt), L"{n}", std::to_wstring(elapsed / 60));
    } else if (elapsed < 86400) {
        rel = tv::i18n::format(T(tv::i18n::Key::TimeHourAgoFmt), L"{n}", std::to_wstring(elapsed / 3600));
    } else {
        rel = tv::i18n::format(T(tv::i18n::Key::TimeDayAgoFmt), L"{n}", std::to_wstring(elapsed / 86400));
    }
    return base + L" \u00B7 " + rel;
}

bool peerIsControlling(const Peer &peer) {
    if (peer.id.empty() || !peer.available || stalePeers) return false;
    return std::find(model.controllingPeerIds.begin(), model.controllingPeerIds.end(), peer.id) !=
           model.controllingPeerIds.end();
}

std::wstring peerActionLabel(const Peer &peer) {
    if (!peer.available) {
        return T(tv::i18n::Key::DeviceWakeBtn);
    }
    return (!stalePeers && peer.viewing && !peerIsControlling(peer)) ? T(tv::i18n::Key::DeviceShowBtn)
                                                                     : T(tv::i18n::Key::DeviceConnectBtn);
}

float peerActionButtonWidth(int rowWidthPx) {
    float maxLabelW = 0.0f;
    for (tv::i18n::Key k : {tv::i18n::Key::DeviceConnectBtn, tv::i18n::Key::DeviceShowBtn,
                            tv::i18n::Key::DeviceWakeBtn}) {
        maxLabelW = std::max(maxLabelW, measureTextWidth(T(k), fmtSemiBold.Get()));
    }
    const float qrOuterW = pxf(88.0f);
    const float measuredBtnW = maxLabelW + pxf(24.0f);
    return std::min(std::max(measuredBtnW, qrOuterW), std::max(qrOuterW, float(rowWidthPx) * 0.45f));
}

std::wstring peerRelaySubtitle(const Peer &peer, std::string &relayTagOut) {
    std::string region;
    const bool isRelayed = peerRelayInfo(peer, region);
    const bool isPeerRelay = !stalePeers && peer.networkPath == "peer-relay";
    relayTagOut = region.empty() ? "DERP" : ("DERP (" + region + ")");
    std::wstring sub;
    if (!stalePeers && peer.viewing) {
        sub = T(tv::i18n::Key::DeviceConnected);
        if (peer.latencyMs) {
            sub += L" \u00B7 " + std::to_wstring(*peer.latencyMs) + L" ms";
        }
        if (isRelayed) {
            sub += L" \u00B7 " + wide(relayTagOut);
        } else if (isPeerRelay) {
            sub += L" \u00B7 Peer relay";
        }
        return sub;
    }
    if (peer.latencyMs) {
        sub = std::to_wstring(*peer.latencyMs) + L" ms";
    }
    if (isRelayed) {
        if (!sub.empty()) sub += L" \u00B7 ";
        sub += wide(relayTagOut);
    } else if (isPeerRelay) {
        if (!sub.empty()) sub += L" \u00B7 ";
        sub += L"Peer relay";
    }
    if (sub.empty()) {
        sub = T(tv::i18n::Key::DeviceOnline);
    }
    return sub;
}

RECT peerRelayLinkRect(size_t index) {
    if (stalePeers || index >= peers.size() || FirstPeer + index >= controls.size())
        return {};
    if (!peers[index].available || peerIsControlling(peers[index]))
        return {};
    if (!copiedPeerDns.empty() && copiedPeerDns == peers[index].dns)
        return {};
    std::string region;
    if (!peerRelayInfo(peers[index], region))
        return {};
    const auto &c = controls[FirstPeer + index];
    if (!c.visible)
        return {};
    const int bw = c.rect.right - c.rect.left;
    if (bw <= 0)
        return {};

    float btnW = peerActionButtonWidth(bw);
    float btnX = float(bw) - pxf(15.0f) - btnW;

    const float baseX = pxf(60.0f);
    const float barW = pxf(2.5f);
    const float barGap = pxf(1.5f);
    const float subX = baseX + 3.0f * barW + 2.0f * barGap + pxf(5.0f);
    const float iconR = pxf(5.5f);
    const float iconGap = pxf(4.5f);
    const float maxSubW = std::max(pxf(40.0f), btnX - subX - iconGap - iconR * 2.0f - pxf(10.0f));
    std::string relayTag;
    std::wstring sub = peerRelaySubtitle(peers[index], relayTag);
    const float textW = std::min(measureTextWidth(sub, fmtSmall.Get()), maxSubW);
    const float rightLocal = std::min(btnX - pxf(8.0f), subX + textW + iconGap + iconR * 2.0f + pxf(2.0f));

    RECT rc{
        c.rect.left + int(std::floor(baseX - pxf(2.0f))),
        c.rect.top + int(std::floor(pxf(28.0f))),
        c.rect.left + int(std::ceil(rightLocal)),
        c.rect.top + int(std::ceil(pxf(48.0f))),
    };
    RECT client{};
    if (window && GetClientRect(window, &client)) {
        RECT middle{0, px(kHeaderH), client.right, px(height - kFooterH)};
        RECT clipped{};
        if (!IntersectRect(&clipped, &rc, &middle))
            return {};
        return clipped;
    }
    return rc;
}

RECT peerNameRect(size_t index) {
    if (index >= peers.size() || FirstPeer + index >= controls.size())
        return {};
    const auto &peer = peers[index];
    if (peer.url.empty())
        return {};
    const auto &c = controls[FirstPeer + index];
    if (!c.visible)
        return {};
    const int bw = c.rect.right - c.rect.left;
    if (bw <= 0)
        return {};

    const bool hasAction = peer.available || peer.canWake;
    float btnW = peerActionButtonWidth(bw);
    float rightEdge = hasAction ? (float(bw) - pxf(15.0f) - btnW) : (float(bw) - pxf(15.0f));

    float nameW = std::max(pxf(60.0f), rightEdge - pxf(72.0f));
    float textW = std::min(measureTextWidth(peer.name, fmtPeer.Get()), nameW);
    if (textW <= 0.0f)
        return {};

    RECT rc{
        c.rect.left + int(std::floor(pxf(60.0f))),
        c.rect.top + int(std::floor(pxf(8.0f))),
        c.rect.left + int(std::ceil(pxf(60.0f) + textW + pxf(2.0f))),
        c.rect.top + int(std::ceil(pxf(30.0f))),
    };
    RECT client{};
    if (window && GetClientRect(window, &client)) {
        RECT middle{0, px(kHeaderH), client.right, px(height - kFooterH)};
        RECT clipped{};
        if (!IntersectRect(&clipped, &rc, &middle))
            return {};
        return clipped;
    }
    return rc;
}

} // namespace panel_ui
