#include "PanelState.h"
#include <UIAutomation.h>
#include <atomic>

namespace panel_ui {
namespace {

std::vector<int> visibleInteractiveIds() {
    std::vector<int> ids{TabTailscale, TabDirect, SettingsBtn, WinMinBtn, WinCloseBtn, Copy, TsOpenConsole, TsGetTailscale,
                         TsCopyAiBtn, DirPortPill, DirToggle, DirCopyAiBtn, DirAddrCombo, DirCopyBtn, DirResetBtn};
    for (int id = FirstPeer; id < int(controls.size()); ++id) ids.push_back(id);
    ids.insert(ids.end(), {FooterVersion, RemoteUnlock, Login});
    std::erase_if(ids, [](int id) { return id < 0 || id >= int(controls.size()) || !controls[id].visible; });
    return ids;
}

bool isToggleId(int id) {
    return id == Login || id == RemoteUnlock || id == DirToggle;
}

int stablePeerRuntimeId(const std::wstring &dns) {
    uint32_t h = 2166136261u;
    for (wchar_t ch : dns) {
        h ^= uint32_t(ch);
        h *= 16777619u;
    }
    return 10000 + int(h & 0x3FFFFFFFu);
}

std::wstring automationIdFor(int id) {
    switch (id) {
    case TabTailscale:  return L"TabTailscale";
    case TabDirect:     return L"TabDirect";
    case Copy:          return L"Copy";
    case TsOpenConsole: return L"TsOpenConsole";
    case TsGetTailscale: return L"TsGetTailscale";
    case TsCopyAiBtn:   return L"TsCopyAiBtn";
    case DirCopyAiBtn:  return L"DirCopyAiBtn";
    case DirToggle:     return L"DirToggle";
    case DirCopyBtn:    return L"DirCopyBtn";
    case DirResetBtn:   return L"DirResetBtn";
    case DirPortPill:   return L"DirPortPill";
    case DirAddrCombo:  return L"DirAddrCombo";
    case FooterVersion: return L"FooterVersion";
    case RemoteUnlock:  return L"RemoteUnlock";
    case Login:         return L"Login";
    case SettingsBtn:   return L"SettingsBtn";
    case WinMinBtn:     return L"WinMinBtn";
    case WinCloseBtn:   return L"WinCloseBtn";
    default: break;
    }
    if (id >= FirstPeer && size_t(id - FirstPeer) < peers.size()) {
        return L"Peer:" + peers[id - FirstPeer].dns;
    }
    return L"Control" + std::to_wstring(id);
}

std::wstring nameFor(int id) {
    switch (id) {
    case TabTailscale: return L"Tailscale";
    case TabDirect:    return L"LAN / VPN";
    case SettingsBtn:  return T(tv::i18n::Key::SettingsTooltip);
    case WinMinBtn:    return L"Minimize";
    case WinCloseBtn:  return L"Close";
    case DirToggle:    return T(tv::i18n::Key::DirectCardTitle);
    case DirResetBtn:  return T(tv::i18n::Key::DirectRotateTooltip);
    default: break;
    }
    if (id >= FirstPeer && size_t(id - FirstPeer) < peers.size()) {
        return tv::i18n::format(
            T(stalePeers ? tv::i18n::Key::DeviceAccessibleLastSeenFmt : tv::i18n::Key::DeviceAccessibleOnlineFmt),
            L"{name}", peers[id - FirstPeer].name);
    }
    if (id >= 0 && id < int(controls.size()) && !controls[id].text.empty()) {
        return controls[id].text;
    }
    return automationIdFor(id);
}

long controlTypeFor(int id) {
    if (id == TabTailscale || id == TabDirect) return UIA_TabItemControlTypeId;
    if (id == TsGetTailscale) return UIA_HyperlinkControlTypeId;
    if (isToggleId(id)) return UIA_CheckBoxControlTypeId;
    return UIA_ButtonControlTypeId;
}

void setBstrVariant(VARIANT *out, const std::wstring &s) {
    out->vt = VT_BSTR;
    out->bstrVal = SysAllocStringLen(s.c_str(), UINT(s.size()));
}

bool clippedControlClientRect(HWND hwnd, int id, RECT &out) {
    const auto &c = controls[id];
    out = c.rect;
    if (!c.scrollable) {
        return out.right > out.left && out.bottom > out.top;
    }
    RECT client{};
    GetClientRect(hwnd, &client);
    RECT clip{0, px(kHeaderH), client.right, px(height - kFooterH)};
    if (id < FirstPeer) {
        RECT cardClip{0, px(82) - scrollY, client.right, int(std::lround(pxf(82.0f + currentCardH))) - scrollY};
        if (!IntersectRect(&clip, &clip, &cardClip)) {
            SetRectEmpty(&out);
            return false;
        }
    }
    if (!IntersectRect(&out, &c.rect, &clip)) {
        SetRectEmpty(&out);
        return false;
    }
    return out.right > out.left && out.bottom > out.top;
}

class PanelItemProvider;

class PanelRootProvider final : public IRawElementProviderSimple,
                                public IRawElementProviderFragment,
                                public IRawElementProviderFragmentRoot {
public:
    explicit PanelRootProvider(HWND hwnd) : hwnd_(hwnd) {}
    HWND hwnd() const { return hwnd_; }
    void disconnect() { hwnd_ = nullptr; }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n = --ref_;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) {
            *ppv = static_cast<IRawElementProviderSimple *>(this);
        } else if (riid == __uuidof(IRawElementProviderFragment)) {
            *ppv = static_cast<IRawElementProviderFragment *>(this);
        } else if (riid == __uuidof(IRawElementProviderFragmentRoot)) {
            *ppv = static_cast<IRawElementProviderFragmentRoot *>(this);
        } else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID, IUnknown **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID propId, VARIANT *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        VariantInit(pRetVal);
        if (!hwnd_) return UIA_E_ELEMENTNOTAVAILABLE;
        switch (propId) {
        case UIA_ControlTypePropertyId:
            pRetVal->vt = VT_I4;
            pRetVal->lVal = UIA_WindowControlTypeId;
            break;
        case UIA_NamePropertyId:
            setBstrVariant(pRetVal, T(tv::i18n::Key::AppTitle));
            break;
        case UIA_AutomationIdPropertyId:
            setBstrVariant(pRetVal, L"TailRemotePanel");
            break;
        case UIA_IsKeyboardFocusablePropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = VARIANT_TRUE;
            break;
        default: break;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        if (!hwnd_) { *pRetVal = nullptr; return UIA_E_ELEMENTNOTAVAILABLE; }
        return UiaHostProviderFromHwnd(hwnd_, pRetVal);
    }

    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment **pRetVal) override;
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        if (!hwnd_) return UIA_E_ELEMENTNOTAVAILABLE;
        RECT r{};
        GetWindowRect(hwnd_, &r);
        pRetVal->left = r.left;
        pRetVal->top = r.top;
        pRetVal->width = r.right - r.left;
        pRetVal->height = r.bottom - r.top;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override {
        if (!hwnd_) return UIA_E_ELEMENTNOTAVAILABLE;
        ::SetFocus(hwnd_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = static_cast<IRawElementProviderFragmentRoot *>(this);
        AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment **pRetVal) override;
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment **pRetVal) override;

private:
    std::atomic<ULONG> ref_{1};
    HWND hwnd_ = nullptr;
};

class PanelItemProvider final : public IRawElementProviderSimple,
                                public IRawElementProviderFragment,
                                public IInvokeProvider,
                                public IToggleProvider {
public:
    static PanelItemProvider *create(PanelRootProvider *root, int id) {
        if (id >= FirstPeer && size_t(id - FirstPeer) < peers.size()) {
            return new PanelItemProvider(root, FirstPeer, peers[id - FirstPeer].dns);
        }
        return new PanelItemProvider(root, id, {});
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n = --ref_;
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) {
            *ppv = static_cast<IRawElementProviderSimple *>(this);
        } else if (riid == __uuidof(IRawElementProviderFragment)) {
            *ppv = static_cast<IRawElementProviderFragment *>(this);
        } else if (riid == __uuidof(IInvokeProvider)) {
            *ppv = static_cast<IInvokeProvider *>(this);
        } else if (riid == __uuidof(IToggleProvider) && isToggleId(staticId_)) {
            *ppv = static_cast<IToggleProvider *>(this);
        } else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID patternId, IUnknown **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        if (patternId == UIA_InvokePatternId) {
            *pRetVal = static_cast<IInvokeProvider *>(this);
            AddRef();
            return S_OK;
        }
        if (patternId == UIA_TogglePatternId && isToggleId(staticId_)) {
            *pRetVal = static_cast<IToggleProvider *>(this);
            AddRef();
            return S_OK;
        }
        *pRetVal = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID propId, VARIANT *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        VariantInit(pRetVal);
        int id = resolveId();
        if (id < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        switch (propId) {
        case UIA_AutomationIdPropertyId:
            setBstrVariant(pRetVal, automationIdFor(id));
            break;
        case UIA_NamePropertyId:
            setBstrVariant(pRetVal, nameFor(id));
            break;
        case UIA_ControlTypePropertyId:
            pRetVal->vt = VT_I4;
            pRetVal->lVal = controlTypeFor(id);
            break;
        case UIA_IsEnabledPropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = controls[id].enabled ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        case UIA_IsKeyboardFocusablePropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = controls[id].enabled ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        case UIA_HasKeyboardFocusPropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = (focused == id && GetFocus() == root_->hwnd()) ? VARIANT_TRUE : VARIANT_FALSE;
            break;
        case UIA_IsOffscreenPropertyId: {
            RECT vis{};
            bool onScreen = clippedControlClientRect(root_->hwnd(), id, vis);
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = onScreen ? VARIANT_FALSE : VARIANT_TRUE;
            break;
        }
        case UIA_IsControlElementPropertyId:
        case UIA_IsContentElementPropertyId:
            pRetVal->vt = VT_BOOL;
            pRetVal->boolVal = VARIANT_TRUE;
            break;
        default: break;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        if (!root_->hwnd()) return UIA_E_ELEMENTNOTAVAILABLE;
        if (direction == NavigateDirection_Parent) {
            *pRetVal = static_cast<IRawElementProviderFragment *>(root_.Get());
            root_->AddRef();
            return S_OK;
        }
        if (direction != NavigateDirection_NextSibling && direction != NavigateDirection_PreviousSibling) {
            return S_OK;
        }
        int id = resolveId();
        if (id < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        auto ids = visibleInteractiveIds();
        auto it = std::find(ids.begin(), ids.end(), id);
        if (it == ids.end()) return S_OK;
        if (direction == NavigateDirection_NextSibling && it + 1 != ids.end()) {
            *pRetVal = PanelItemProvider::create(root_.Get(), *(it + 1));
        } else if (direction == NavigateDirection_PreviousSibling && it != ids.begin()) {
            *pRetVal = PanelItemProvider::create(root_.Get(), *(it - 1));
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        SAFEARRAY *sa = SafeArrayCreateVector(VT_I4, 0, 2);
        if (!sa) return E_OUTOFMEMORY;
        LONG idx0 = 0, idx1 = 1;
        int v0 = UiaAppendRuntimeId;
        int v1 = peerDns_.empty() ? staticId_ : stablePeerRuntimeId(peerDns_);
        SafeArrayPutElement(sa, &idx0, &v0);
        SafeArrayPutElement(sa, &idx1, &v1);
        *pRetVal = sa;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        int id = resolveId();
        if (id < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        RECT r{};
        if (!clippedControlClientRect(root_->hwnd(), id, r)) {
            *pRetVal = {0, 0, 0, 0};
            return S_OK;
        }
        MapWindowPoints(root_->hwnd(), nullptr, reinterpret_cast<POINT *>(&r), 2);
        pRetVal->left = r.left;
        pRetVal->top = r.top;
        pRetVal->width = r.right - r.left;
        pRetVal->height = r.bottom - r.top;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override {
        int id = resolveId();
        if (id < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!controls[id].enabled) return UIA_E_ELEMENTNOTENABLED;
        ::SetFocus(root_->hwnd());
        focused = id;
        keyboardFocus = true;
        if (controls[id].scrollable) {
            scrollY += std::min(0L, controls[id].rect.top - px(kHeaderH)) +
                       std::max(0L, controls[id].rect.bottom - px(height - kFooterH));
            layout();
        } else {
            InvalidateRect(root_->hwnd(), nullptr, FALSE);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot **pRetVal) override {
        if (!pRetVal) return E_POINTER;
        *pRetVal = static_cast<IRawElementProviderFragmentRoot *>(root_.Get());
        root_->AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Invoke() override {
        int id = resolveId();
        if (id < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!controls[id].enabled) return UIA_E_ELEMENTNOTENABLED;
        if (!peerDns_.empty()) {
            auto *copy = new std::wstring(peerDns_);
            if (!PostMessageW(root_->hwnd(), uiaActivateMsg, 0, reinterpret_cast<LPARAM>(copy))) {
                delete copy;
                return E_FAIL;
            }
        } else if (!PostMessageW(root_->hwnd(), uiaActivateMsg, WPARAM(id), 0)) {
            return E_FAIL;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Toggle() override {
        return Invoke();
    }
    HRESULT STDMETHODCALLTYPE get_ToggleState(ToggleState *pRetVal) override {
        if (!pRetVal) return E_POINTER;
        int id = resolveId();
        if (id < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        bool on = (id == Login)        ? model.login
                : (id == RemoteUnlock) ? model.remoteUnlock
                                       : model.directEnabled;
        *pRetVal = on ? ToggleState_On : ToggleState_Off;
        return S_OK;
    }

private:
    PanelItemProvider(PanelRootProvider *root, int id, std::wstring peerDns)
        : root_(root), staticId_(id), peerDns_(std::move(peerDns)) {}

    int resolveId() const {
        if (!root_ || !root_->hwnd()) return -1;
        if (!peerDns_.empty()) {
            for (size_t i = 0; i < peers.size(); ++i) {
                if (peers[i].dns == peerDns_) {
                    int idx = FirstPeer + int(i);
                    return (idx < int(controls.size()) && controls[idx].visible) ? idx : -1;
                }
            }
            return -1;
        }
        return (staticId_ >= 0 && staticId_ < int(controls.size()) && controls[staticId_].visible) ? staticId_ : -1;
    }

    std::atomic<ULONG> ref_{1};
    ComPtr<PanelRootProvider> root_;
    int staticId_ = 0;
    std::wstring peerDns_;
};

HRESULT STDMETHODCALLTYPE PanelRootProvider::Navigate(NavigateDirection direction, IRawElementProviderFragment **pRetVal) {
    if (!pRetVal) return E_POINTER;
    *pRetVal = nullptr;
    if (!hwnd_) return UIA_E_ELEMENTNOTAVAILABLE;
    if (direction == NavigateDirection_FirstChild || direction == NavigateDirection_LastChild) {
        auto ids = visibleInteractiveIds();
        if (!ids.empty()) {
            int target = (direction == NavigateDirection_FirstChild) ? ids.front() : ids.back();
            *pRetVal = PanelItemProvider::create(this, target);
        }
    }
    return S_OK;
}

HRESULT STDMETHODCALLTYPE PanelRootProvider::ElementProviderFromPoint(double x, double y,
                                                                      IRawElementProviderFragment **pRetVal) {
    if (!pRetVal) return E_POINTER;
    *pRetVal = nullptr;
    if (!hwnd_) return UIA_E_ELEMENTNOTAVAILABLE;
    POINT pt{int(std::lround(x)), int(std::lround(y))};
    ScreenToClient(hwnd_, &pt);
    for (int id : visibleInteractiveIds()) {
        RECT vis{};
        if (clippedControlClientRect(hwnd_, id, vis) && PtInRect(&vis, pt)) {
            *pRetVal = PanelItemProvider::create(this, id);
            return S_OK;
        }
    }
    *pRetVal = static_cast<IRawElementProviderFragment *>(this);
    AddRef();
    return S_OK;
}

HRESULT STDMETHODCALLTYPE PanelRootProvider::GetFocus(IRawElementProviderFragment **pRetVal) {
    if (!pRetVal) return E_POINTER;
    *pRetVal = nullptr;
    if (!hwnd_) return UIA_E_ELEMENTNOTAVAILABLE;
    if (::GetFocus() != hwnd_) return S_OK;
    auto ids = visibleInteractiveIds();
    if (std::find(ids.begin(), ids.end(), focused) != ids.end()) {
        *pRetVal = PanelItemProvider::create(this, focused);
    }
    return S_OK;
}

ComPtr<PanelRootProvider> gRootProvider;

} // namespace

LRESULT handlePanelGetObject(HWND w, WPARAM a, LPARAM b) {
    if (static_cast<long>(b) != UiaRootObjectId) {
        return DefWindowProcW(w, WM_GETOBJECT, a, b);
    }
    if (!gRootProvider || gRootProvider->hwnd() != w) {
        gRootProvider.Attach(new PanelRootProvider(w));
    }
    return UiaReturnRawElementProvider(w, a, b, static_cast<IRawElementProviderSimple *>(gRootProvider.Get()));
}

void detachPanelUia(HWND w) {
    if (gRootProvider) {
        gRootProvider->disconnect();
        UiaDisconnectProvider(static_cast<IRawElementProviderSimple *>(gRootProvider.Get()));
        gRootProvider.Reset();
    }
    UiaReturnRawElementProvider(w, 0, 0, nullptr);
}

} // namespace panel_ui
