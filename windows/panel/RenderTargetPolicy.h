#pragma once

namespace panel_ui {

enum class PanelRenderMode {
    Default,
    Software,
};

struct PanelRenderTargetPolicy {
    static constexpr int kHardwareRecreateLimit = 2;
    static constexpr int kSoftwareRetryLimit = 2;

    bool softwareFallback = false;
    int consecutiveFailures = 0;

    PanelRenderMode preferredMode() const {
        return softwareFallback ? PanelRenderMode::Software : PanelRenderMode::Default;
    }

    bool onCreateFailure(PanelRenderMode attemptedMode) {
        if (attemptedMode == PanelRenderMode::Default && !softwareFallback) {
            softwareFallback = true;
            consecutiveFailures = 0;
            return true;
        }
        return false;
    }

    void onDrawSuccess() {
        consecutiveFailures = 0;
    }

    bool onDrawFailure(bool isRecreateTarget, bool *switchedToSoftwareOut = nullptr) {
        if (switchedToSoftwareOut)
            *switchedToSoftwareOut = false;
        ++consecutiveFailures;
        if (!softwareFallback) {
            if (!isRecreateTarget || consecutiveFailures >= kHardwareRecreateLimit) {
                softwareFallback = true;
                consecutiveFailures = 0;
                if (switchedToSoftwareOut)
                    *switchedToSoftwareOut = true;
            }
            return true;
        }
        return consecutiveFailures <= kSoftwareRetryLimit;
    }

    void reset() {
        softwareFallback = false;
        consecutiveFailures = 0;
    }
};

} // namespace panel_ui
