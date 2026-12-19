#include "../host/media/CapturePolicy.h"
#include "../host/media/EncoderSelection.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace tv;

static int g_checks = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

static bool near(uint8_t actual, int expected, int tol = 1) {
    return std::abs(static_cast<int>(actual) - expected) <= tol;
}

static void fillBgra(std::vector<uint8_t>& buf, int stride, int width, int height,
                     uint8_t r, uint8_t g, uint8_t b) {
    buf.assign(static_cast<size_t>(stride) * static_cast<size_t>(height), 0xCC);
    for (int y = 0; y < height; ++y) {
        uint8_t* row = buf.data() + static_cast<size_t>(y) * static_cast<size_t>(stride);
        for (int x = 0; x < width; ++x) {
            row[x * 4 + 0] = b;
            row[x * 4 + 1] = g;
            row[x * 4 + 2] = r;
            row[x * 4 + 3] = 255;
        }
    }
}

static void testSoftwareFallbackPolicy() {
    CHECK(!shouldUseSoftwareGdiFallback(false, false, false, false));
    CHECK(shouldUseSoftwareGdiFallback(false, true, false, false));
    CHECK(shouldUseSoftwareGdiFallback(false, false, true, false));
    CHECK(shouldUseSoftwareGdiFallback(false, false, false, true));

    CHECK(!shouldUseSoftwareGdiFallback(true, false, false, false));
    CHECK(!shouldUseSoftwareGdiFallback(true, true, false, false));
    CHECK(!shouldUseSoftwareGdiFallback(true, false, true, false));
    CHECK(!shouldUseSoftwareGdiFallback(true, false, false, true));
}

static void testBgraToNv12Bt709Colors() {
    struct Case {
        uint8_t r, g, b;
        int y, u, v;
    };
    const Case cases[] = {
        {0,   0,   0,   16,  128, 128},
        {255, 255, 255, 235, 128, 128},
        {255, 0,   0,   63,  102, 240},
        {0,   255, 0,   173, 42,  26},
        {0,   0,   255, 32,  240, 118},
    };
    constexpr int w = 4, h = 4, stride = w * 4 + 12;
    std::vector<uint8_t> bgra;
    std::vector<uint8_t> nv12(static_cast<size_t>(w * h * 3 / 2), 0);

    for (const auto& c : cases) {
        fillBgra(bgra, stride, w, h, c.r, c.g, c.b);
        bgraToNv12Bt709(bgra.data(), stride, w, h, nv12.data());
        for (int i = 0; i < w * h; ++i) {
            CHECK(near(nv12[i], c.y));
        }
        const uint8_t* uv = nv12.data() + w * h;
        for (int i = 0; i < w * h / 2; i += 2) {
            CHECK(near(uv[i], c.u));
            CHECK(near(uv[i + 1], c.v));
        }
    }
}

static void testBgraToNv12OddDimensionsAndSubsampling() {
    constexpr int w = 5, h = 3, stride = w * 4 + 8;
    constexpr int dstW = 4, dstH = 2;
    constexpr size_t nv12Bytes = static_cast<size_t>(dstW * dstH * 3 / 2);
    std::vector<uint8_t> bgra;
    fillBgra(bgra, stride, w, h, 0, 0, 0);

    auto setPx = [&](int x, int y, uint8_t r, uint8_t g, uint8_t b) {
        uint8_t* p = bgra.data() + static_cast<size_t>(y) * static_cast<size_t>(stride) + x * 4;
        p[0] = b; p[1] = g; p[2] = r; p[3] = 255;
    };
    setPx(0, 0, 255, 255, 255);
    setPx(1, 0, 0, 0, 0);
    setPx(0, 1, 0, 0, 0);
    setPx(1, 1, 255, 255, 255);
    setPx(2, 0, 255, 0, 0);
    setPx(3, 0, 255, 0, 0);
    setPx(2, 1, 255, 0, 0);
    setPx(3, 1, 255, 0, 0);
    setPx(4, 0, 0, 255, 0);
    setPx(0, 2, 0, 0, 255);

    std::vector<uint8_t> nv12(nv12Bytes + 16, 0xA5);
    bgraToNv12Bt709(bgra.data(), stride, w, h, nv12.data());

    CHECK(nv12[0] == 235);
    CHECK(nv12[1] == 16);
    CHECK(nv12[dstW + 0] == 16);
    CHECK(nv12[dstW + 1] == 235);
    CHECK(near(nv12[2], 63));
    CHECK(near(nv12[3], 63));
    CHECK(near(nv12[dstW + 2], 63));
    CHECK(near(nv12[dstW + 3], 63));

    const uint8_t* uv = nv12.data() + dstW * dstH;
    CHECK(near(uv[0], 128));
    CHECK(near(uv[1], 128));
    CHECK(near(uv[2], 102));
    CHECK(near(uv[3], 240));

    for (size_t i = nv12Bytes; i < nv12.size(); ++i) {
        CHECK(nv12[i] == 0xA5);
    }

    std::vector<uint8_t> guard(8, 0x5A);
    bgraToNv12Bt709(bgra.data(), stride, 1, 2, guard.data());
    bgraToNv12Bt709(bgra.data(), stride, 2, 1, guard.data());
    bgraToNv12Bt709(bgra.data(), 4, 4, 2, guard.data());
    bgraToNv12Bt709(nullptr, stride, 2, 2, guard.data());
    for (uint8_t v : guard) CHECK(v == 0x5A);
}

static void testDesktopSwitchPolicy() {
    CHECK(desktopRespawnBackoffMs(1) == 0);
    CHECK(desktopRespawnBackoffMs(2) == 0);
    CHECK(desktopRespawnBackoffMs(3) == 50);
    CHECK(desktopRespawnBackoffMs(5) == 50);
    CHECK(desktopRespawnBackoffMs(6) == 150);

    CHECK(!shouldRetryFreshThreadDesktopAttach(0u));
    CHECK(!shouldRetryFreshThreadDesktopAttach(5u));
    CHECK(!shouldRetryFreshThreadDesktopAttach(170u));
    CHECK(shouldRetryFreshThreadDesktopAttach(1u));
    CHECK(shouldRetryFreshThreadDesktopAttach(2u));
    CHECK(shouldRetryFreshThreadDesktopAttach(31u));
}

static void testSoftwareBridgeRecoveryPolicy() {
    CHECK(!shouldProbeSoftwareBridgeRecovery(false, true, false, true, 5000, 2000));
    CHECK(!shouldProbeSoftwareBridgeRecovery(true, false, false, true, 5000, 2000));
    CHECK(!shouldProbeSoftwareBridgeRecovery(true, true, true, true, 5000, 2000));
    CHECK(!shouldProbeSoftwareBridgeRecovery(true, true, false, false, 5000, 2000));
    CHECK(!shouldProbeSoftwareBridgeRecovery(true, true, false, true, 5000, 0));
    CHECK(!shouldProbeSoftwareBridgeRecovery(true, true, false, true, 1999, 2000));
    CHECK(shouldProbeSoftwareBridgeRecovery(true, true, false, true, 2000, 2000));
    CHECK(shouldProbeSoftwareBridgeRecovery(true, true, false, true, 5000, 2000));

    SoftwareBridgeRecoveryState state{};
    CHECK(softwareBridgeProbeIntervalMs(state) == kSoftwareBridgeProbeMs);
    CHECK(softwareBridgeSuppressedPid(state) == 0u);

    beginSoftwareBridgeRecovery(state, 100u);
    CHECK(state.probedPid == 100u);
    resetSoftwareBridgeRecovery(state);
    CHECK(state.probedPid == 0u);
    CHECK(softwareBridgeProbeIntervalMs(state) == kSoftwareBridgeProbeMs);
    CHECK(softwareBridgeSuppressedPid(state) == 0u);

    beginSoftwareBridgeRecovery(state, 100u);
    recordSoftwareBridgeRecoveryFailure(state);
    CHECK(state.probedPid == 0u);
    CHECK(state.consecutiveFailures == 1);
    CHECK(state.lastFailedPid == 100u);
    CHECK(softwareBridgeProbeIntervalMs(state) == 5000u);
    CHECK(softwareBridgeSuppressedPid(state) == 0u);

    // Calling recordFailure when not pending is a no-op.
    recordSoftwareBridgeRecoveryFailure(state);
    CHECK(state.consecutiveFailures == 1);

    beginSoftwareBridgeRecovery(state, 100u);
    recordSoftwareBridgeRecoveryFailure(state);
    CHECK(state.consecutiveFailures == 2);
    CHECK(softwareBridgeProbeIntervalMs(state) == 15000u);
    CHECK(softwareBridgeSuppressedPid(state) == 100u);

    // A different tray PID gets a fresh retry budget.
    beginSoftwareBridgeRecovery(state, 200u);
    recordSoftwareBridgeRecoveryFailure(state);
    CHECK(state.consecutiveFailures == 1);
    CHECK(state.lastFailedPid == 200u);
    CHECK(softwareBridgeProbeIntervalMs(state) == 5000u);
    CHECK(softwareBridgeSuppressedPid(state) == 0u);

    // Non-bridge recreate / display switch resets completely.
    resetSoftwareBridgeRecovery(state);
    CHECK(state.consecutiveFailures == 0);
    CHECK(state.lastFailedPid == 0u);
    CHECK(softwareBridgeProbeIntervalMs(state) == kSoftwareBridgeProbeMs);
    CHECK(softwareBridgeSuppressedPid(state) == 0u);
}

void testSystemCursorHiddenPolicy() {
    CHECK(!isSystemCursorHidden(false, 0u, true, true));
    CHECK(!isSystemCursorHidden(true, 0u, false, true));
    CHECK(!isSystemCursorHidden(true, 0u, true, false));
    CHECK(!isSystemCursorHidden(true, 0x00000001u, true, true));
    CHECK(!isSystemCursorHidden(true, 0x00000002u, true, true));
    CHECK(!isSystemCursorHidden(true, 0x00000003u, true, true));
    CHECK(isSystemCursorHidden(true, 0u, true, true));
}

void testCaptureErrorCodePolicy() {
    CHECK(std::strcmp(resolveCaptureErrorCode(true), "session-locked") == 0);
    CHECK(std::strcmp(resolveCaptureErrorCode(false), "") == 0);
}

void testHardwareEncoderWatchdogAndTransferPolicy() {
    CHECK(useBt709SdrTransfer(0x1002u, "H.264 Encoder"));
    CHECK(useBt709SdrTransfer(0u, "AMD H.264 Hardware Encoder MFT"));
    CHECK(useBt709SdrTransfer(0u, "AMF H.264 Encoder"));
    CHECK(!useBt709SdrTransfer(0x10DEu, "NVIDIA H.264 Encoder MFT"));
    CHECK(!useBt709SdrTransfer(0x8086u, "Intel Quick Sync Video H.264 Encoder MFT"));
    CHECK(!useBt709SdrTransfer(0u, "H264 Encoder MFT"));

    CHECK(isHardwareEncoderImplementation("h264_mf"));
    CHECK(isHardwareEncoderImplementation("h264_mf (GPU 1)"));
    CHECK(isHardwareEncoderImplementation("hevc_mf"));
    CHECK(!isHardwareEncoderImplementation("h264_mf_software"));
    CHECK(!isHardwareEncoderImplementation(""));

    HardwareEncoderWatchdog sw{};
    sw.reset(false);
    for (int i = 0; i < 60; ++i) {
        CHECK(!sw.recordSubmitAndCheckStalled(1000 + i * 200, 0));
    }

    HardwareEncoderWatchdog hw{};
    hw.reset(true);
    for (int i = 0; i < 19; ++i) {
        CHECK(!hw.recordSubmitAndCheckStalled(1000 + i * 200, 0));
    }
    CHECK(hw.recordSubmitAndCheckStalled(1000 + 19 * 200, 0));

    hw.reset(true);
    for (int i = 0; i < 25; ++i) {
        CHECK(!hw.recordSubmitAndCheckStalled(5000 + i * 50, 0));
    }
    CHECK(!hw.recordSubmitAndCheckStalled(7499, 0));
    CHECK(hw.recordSubmitAndCheckStalled(7500, 0));

    hw.reset(true);
    CHECK(!hw.recordSubmitAndCheckStalled(1000, 0));
    CHECK(!hw.recordSubmitAndCheckStalled(1100, 1));
    CHECK(!hw.armed);
    for (int i = 0; i < 30; ++i) {
        CHECK(!hw.recordSubmitAndCheckStalled(5000 + i * 200, 0));
    }
}

int main() {
    testSoftwareFallbackPolicy();
    testSoftwareBridgeRecoveryPolicy();
    testDesktopSwitchPolicy();
    testBgraToNv12Bt709Colors();
    testBgraToNv12OddDimensionsAndSubsampling();
    testSystemCursorHiddenPolicy();
    testCaptureErrorCodePolicy();
    testHardwareEncoderWatchdogAndTransferPolicy();
    std::printf("PASS test_software_fallback (%d checks)\n", g_checks);
    return 0;
}
