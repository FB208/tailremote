#pragma once

#include "PanelInternal.h"
#include "SmallContainers.h"
#include <thread>

namespace panel_ui {

struct Control {
    RECT rect{};
    std::wstring text;
    bool visible = true, enabled = true, scrollable = false;
};
extern std::vector<Control> controls;
extern int hovered, pressedControl, focused;
extern int pressedPeerRelay;
extern int pressedPeerName;
extern std::wstring copiedPeerDns;
constexpr UINT_PTR kPeerNameTooltipId = 9001;
extern bool keyboardFocus;
extern float tabAnim;
extern HWND tooltipHwnd;
void invalidateControl(int id);
void applyTextRenderingParams();
void activate(int id);
void connectPeer(size_t i);
void wakePeerAt(size_t i);
extern bool startupShowVddGuide, startupManualCheck, startupSilentCheck;
extern std::string appliedLanguage;
extern std::optional<QrCode> directQr;
extern std::wstring directQrText;
extern int directAddrIndex;
extern bool directToggleInFlight;
extern std::optional<bool> desiredDirectEnabled;
extern float currentCardH, targetCardH;
extern float toggleAnim;
extern bool userResized;
extern LARGE_INTEGER animLastQpc, animQpcFreq;
extern bool tsCopied, directCopied, tsAiCopied, dirAiCopied;
extern bool hasFetched;
extern std::optional<bool> pending;
extern bool discovering, stalePeers;
extern std::vector<Peer> peers;
extern tv::FlatMap<std::wstring, ULONGLONG> connectingPeers;
bool isPeerConnecting(const std::wstring &dns);
struct PeerWakeFeedback {
    std::wstring text;
    bool isError = false;
    ULONGLONG expiresAt = 0;
};
struct WakeDonePayload {
    std::wstring key;
    bool ok = false;
    std::wstring text;
};
extern tv::FlatMap<std::wstring, bool> wakingPeers;
extern tv::FlatMap<std::wstring, PeerWakeFeedback> peerWakeFeedback;
inline std::wstring peerFeedbackKey(const Peer &p) {
    return !p.dns.empty() ? p.dns : tv::i18n::toWide(p.id);
}
extern int scrollY;
extern bool busy, settingsBusy, serviceBusy;
extern int width, height;
extern std::optional<QrCode> qr;

// Convenience aliases matching Panel.cpp
inline HWND &window = mainWindow;
inline HWND &portWindow = dialogs.portWindow;
inline HWND &vddWindow = dialogs.vddWindow, &vddStatusLbl = dialogs.vddStatusLbl,
            &vddInstallBtn = dialogs.vddInstallBtn, &vddCancelBtn = dialogs.vddCancelBtn;
inline bool &updateCheckBusy = dialogs.updateCheckBusy, &updateApplyBusy = dialogs.updateApplyBusy;
inline bool &vddBusy = dialogs.vddBusy, &portApplying = dialogs.portApplying;
inline auto &fmtRegular = theme.fmtRegular, &fmtMedium = theme.fmtMedium, &fmtSemiBold = theme.fmtSemiBold,
            &fmtSmall = theme.fmtSmall, &fmtHost = theme.fmtHost, &fmtPeer = theme.fmtPeer,
            &fmtMono = theme.fmtMono, &fmtTabMedium = theme.fmtTabMedium, &fmtTabSemiBold = theme.fmtTabSemiBold;
inline auto &cardShadowBmp = theme.cardShadowBmp, &btnGlowBmp = theme.btnGlowBmp,
            &greenGlowBmp = theme.greenGlowBmp, &compactGlowBmp = theme.compactGlowBmp;
inline auto &highContrast = theme.highContrast, &darkMode = theme.darkMode;
inline auto &textScale = theme.textScale, &dpi = theme.dpi;
inline auto &bg = theme.bg, &card = theme.card, &line = theme.line, &dividerLine = theme.dividerLine, &ink = theme.ink,
            &muted = theme.muted, &accent = theme.accent, &accentText = theme.accentText, &tint = theme.tint,
            &good = theme.good, &goodPill = theme.goodPill, &goodText = theme.goodText, &rowHover = theme.rowHover,
            &btnHover = theme.btnHover, &segTrack = theme.segTrack, &segSelected = theme.segSelected,
            &warnOrange = theme.warnOrange;

// Shared functions across Panel.cpp / PanelLayout.cpp / PanelDraw.cpp / PanelActions.cpp
std::string utf8(const std::wstring &w);
void colors();
void readScale();
RECT box(int x, int y, int w, int ht);
void put(int id, int x, int y, int w, int ht);
void set(int id, const std::wstring &s);
ShareTab loadShareTab();
void saveShareTab(ShareTab tab);

// PanelLayout.cpp
bool isTailscaleHttpsRequired();
bool isTailscaleUnexpectedError();
float desiredCardHeight();
void fitWindowHeight();
void layoutDevices();
void startCardAnimation();
bool compact();
int deviceTop();
int devicesCardHeight();
int totalContentHeight();
int maxContentScroll();
void putScrollable(int id, int x, int y, int w, int ht);
void layout();
void fonts();
void updateTooltipText(int target, const std::wstring &tipText);
void apply(Snapshot next);

// PanelActions.cpp
std::wstring currentDirectShareUrl();
std::wstring currentDirectQrUrl();
void copyTextToClipboard(const std::wstring &text, UINT timerId = 0, UINT durationMs = 1600);
void copyAiPrompt(const std::wstring &context, const std::wstring &rawError, const std::wstring &status,
                  UINT timerId);
void copy();
void pumpDirectToggleQueue();
void toggleDirectOptimistic(bool next);
void beginDiscovery(bool background = false);
void showPeers(std::optional<std::vector<Peer>> &result, bool complete = true);
bool openUrl(const std::wstring &url, bool appMode = false);

// PanelDraw.cpp
void paint();
std::wstring formatOfflineSubtitle(const Peer &peer);
bool peerIsControlling(const Peer &peer);
std::wstring peerActionLabel(const Peer &peer);
float peerActionButtonWidth(int rowWidthPx);
bool peerRelayInfo(const Peer &peer, std::string &regionOut);
std::wstring peerRelaySubtitle(const Peer &peer, std::string &relayTagOut);
RECT peerRelayLinkRect(size_t index);
RECT peerNameRect(size_t index);
void openTroubleshootingDocs();

// PanelMessages.cpp
LRESULT handlePanelTimer(HWND w, UINT_PTR timer);
LRESULT handlePanelAppMessage(HWND w, UINT msg, WPARAM a, LPARAM b);

// PanelUia.cpp
LRESULT handlePanelGetObject(HWND w, WPARAM a, LPARAM b);
void detachPanelUia(HWND w);

} // namespace panel_ui
