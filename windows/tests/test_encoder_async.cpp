#include "MockAsyncMft.h"

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace tv;

static std::atomic<int> g_checks{0};

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

namespace tv {
struct EncoderTestAccess {
    static bool attachMock(Encoder& enc, MockAsyncMft* mock, int width, int height,
                           unsigned inputTimeoutMs, std::string* err, bool providesSamples = false) {
        enc.async_ = true;
        enc.software_ = true;
        enc.width_ = width;
        enc.height_ = height;
        enc.fps_ = 30;
        enc.inputTimeoutMs_ = inputTimeoutMs;
        enc.st_->mft = static_cast<IMFTransform*>(mock);
        enc.st_->events = static_cast<IMFMediaEventGenerator*>(mock);
        enc.st_->shutdown = static_cast<IMFShutdown*>(mock);
        enc.st_->providesSamples = providesSamples;
        enc.st_->outBufferSize = 1024 * 1024;
        return enc.startAsyncEvents(err);
    }

    static void attachSyncMock(Encoder& enc, MockAsyncMft* mock, int width, int height,
                               bool providesSamples = false) {
        enc.async_ = false;
        enc.software_ = true;
        enc.width_ = width;
        enc.height_ = height;
        enc.fps_ = 30;
        enc.st_->mft = static_cast<IMFTransform*>(mock);
        enc.st_->shutdown = static_cast<IMFShutdown*>(mock);
        enc.st_->providesSamples = providesSamples;
        enc.st_->outBufferSize = 1024 * 1024;
    }

    static void setConfiguredOutputType(Encoder& enc, IMFMediaType* type) {
        enc.st_->configuredOutType = type;
    }

    static int pendingOutputs(const Encoder& enc) {
        std::lock_guard lk(enc.st_->stateMutex);
        return enc.st_->pendingOutputs;
    }

    static bool hasAsyncError(const Encoder& enc) {
        std::lock_guard lk(enc.st_->stateMutex);
        return enc.st_->hasAsyncError;
    }
};
} // namespace tv

static void testHungInputCreditTimesOutAndDestroysFast() {
    ComPtr<MockAsyncMft> mock;
    mock.Attach(new MockAsyncMft());
    std::vector<uint8_t> nv12(64 * 64 * 3 / 2, 0x80);

    auto enc = std::make_unique<Encoder>();
    std::string err;
    CHECK(EncoderTestAccess::attachMock(*enc, mock.Get(), 64, 64, 100, &err));
    CHECK(mock->beginGetEventCalls.load() == 1);

    const bool ok = enc->encodeNv12(nv12.data(), 0, true, &err);
    CHECK(!ok);
    CHECK(err.find("Timed out waiting for async encoder input") != std::string::npos);

    const auto t0 = std::chrono::steady_clock::now();
    enc.reset();
    const auto destroyMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0);
    CHECK(destroyMs.count() < 200);
    CHECK(mock->drainMessages.load() == 0);
    CHECK(mock->shutdownCalls.load() == 1);
}

static void testHungOutputTimesOutAndDestroysFast() {
    ComPtr<MockAsyncMft> mock;
    mock.Attach(new MockAsyncMft());
    std::vector<uint8_t> nv12(64 * 64 * 3 / 2, 0x80);

    auto enc = std::make_unique<Encoder>();
    std::string err;
    CHECK(EncoderTestAccess::attachMock(*enc, mock.Get(), 64, 64, 200, &err));
    CHECK(mock->beginGetEventCalls.load() == 1);

    // Emit one input credit; mock will never emit METransformHaveOutput or METransformDrainComplete.
    mock->firePendingEvent(METransformNeedInput);
    CHECK(mock->endGetEventCalls.load() == 1);
    CHECK(mock->beginGetEventCalls.load() == 2);

    CHECK(enc->encodeNv12(nv12.data(), 0, true, &err));
    CHECK(mock->processInputCalls.load() == 1);

    std::string waitErr;
    CHECK(!enc->waitPending(80, &waitErr));
    CHECK(waitErr.find("Timed out waiting for pending encoder output") != std::string::npos);

    std::string drainErr;
    CHECK(!enc->drain(80, &drainErr));
    CHECK(drainErr.find("Timed out draining encoder") != std::string::npos);

    const int drainsBeforeDestroy = mock->drainMessages.load();
    const auto t0 = std::chrono::steady_clock::now();
    enc.reset();
    const auto destroyMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0);
    CHECK(destroyMs.count() < 200);
    // ~Encoder() must skip redundant COMMAND_DRAIN after timeout.
    CHECK(mock->drainMessages.load() == drainsBeforeDestroy);
    CHECK(mock->shutdownCalls.load() == 1);
}

static void testLateCallbackAfterDestroyIsSafe() {
    ComPtr<MockAsyncMft> mock;
    mock.Attach(new MockAsyncMft());

    {
        Encoder enc;
        std::string err;
        CHECK(EncoderTestAccess::attachMock(enc, mock.Get(), 64, 64, 100, &err));
        CHECK(mock->beginGetEventCalls.load() == 1);
    }
    CHECK(mock->shutdownCalls.load() == 1);
    CHECK(mock->endGetEventCalls.load() == 0);

    // Simulate a buggy MFT firing its captured callback after Encoder has already been destroyed.
    mock->firePendingEvent(METransformNeedInput);
    CHECK(mock->endGetEventCalls.load() == 0);
}

static void testHungProcessOutputDestroysAndCleansUpAfterUnblock() {
    ComPtr<MockAsyncMft> mock;
    mock.Attach(new MockAsyncMft());
    mock->blockProcessOutput = true;
    std::vector<uint8_t> nv12(64 * 64 * 3 / 2, 0x80);

    auto enc = std::make_unique<Encoder>();
    std::string err;
    CHECK(EncoderTestAccess::attachMock(*enc, mock.Get(), 64, 64, 200, &err));

    mock->firePendingEvent(METransformNeedInput);
    CHECK(enc->encodeNv12(nv12.data(), 0, true, &err));

    std::thread worker([&] {
        mock->firePendingEvent(METransformHaveOutput);
    });
    {
        std::unique_lock lk(mock->blockMu);
        CHECK(mock->blockCv.wait_for(lk, std::chrono::seconds(2), [&] {
            return mock->enteredProcessOutput;
        }));
    }

    std::string waitErr;
    CHECK(!enc->waitPending(60, &waitErr));

    const auto t0 = std::chrono::steady_clock::now();
    enc.reset();
    const auto destroyMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0);
    CHECK(destroyMs.count() < 350);
    CHECK(mock->shutdownCalls.load() == 0);

    {
        std::lock_guard lk(mock->blockMu);
        mock->releaseProcessOutput = true;
    }
    mock->blockCv.notify_all();
    worker.join();

    CHECK(mock->shutdownCalls.load() == 1);
}

static void testAsyncStreamChangeWaitsForNextHaveOutput() {
    ComPtr<MockAsyncMft> mock;
    mock.Attach(new MockAsyncMft());
    mock->enforceStrictOutputContract = true;
    mock->providesSamples = false;
    mock->outBufferSize = 1024 * 1024;
    mock->outputSteps.push_back({
        MF_E_TRANSFORM_STREAM_CHANGE, {}, 0, false, 0, true, true, 2 * 1024 * 1024
    });
    mock->outputSteps.push_back({
        S_OK, {0x00, 0x00, 0x00, 0x01, 0x67, 0x42}, 0, true, 0, false, false, 0
    });

    std::vector<uint8_t> nv12(64 * 64 * 3 / 2, 0x80);
    std::vector<std::vector<uint8_t>> packets;
    std::vector<int64_t> ptsList;
    std::vector<bool> keyList;

    Encoder enc;
    enc.setPacketCallback([&](const EncodedPacket& p) {
        packets.emplace_back(p.data, p.data + p.size);
        ptsList.push_back(p.pts);
        keyList.push_back(p.key);
    });
    std::string err;
    CHECK(EncoderTestAccess::attachMock(enc, mock.Get(), 64, 64, 200, &err, false));

    mock->firePendingEvent(METransformNeedInput);
    CHECK(enc.encodeNv12(nv12.data(), 9000, true, &err));
    CHECK(EncoderTestAccess::pendingOutputs(enc) == 1);

    mock->firePendingEvent(METransformHaveOutput);
    CHECK(mock->processOutputCalls.load() == 1);
    CHECK(mock->unexpectedProcessOutputCalls.load() == 0);
    CHECK(mock->getOutputAvailableTypeCalls.load() == 1);
    CHECK(mock->setOutputTypeCalls.load() == 1);
    CHECK(mock->getOutputStreamInfoCalls.load() == 1);
    CHECK(mock->beginGetEventCalls.load() == 3);
    CHECK(packets.empty());
    CHECK(EncoderTestAccess::pendingOutputs(enc) == 1);
    CHECK(!EncoderTestAccess::hasAsyncError(enc));

    mock->firePendingEvent(METransformHaveOutput);
    CHECK(mock->processOutputCalls.load() == 2);
    CHECK(mock->unexpectedProcessOutputCalls.load() == 0);
    CHECK(packets.size() == 1);
    CHECK(packets[0] == (std::vector<uint8_t>{0x00, 0x00, 0x00, 0x01, 0x67, 0x42}));
    CHECK(ptsList[0] == 9000);
    CHECK(keyList[0]);
    CHECK(enc.waitPending(200, &err));
    CHECK(EncoderTestAccess::pendingOutputs(enc) == 0);

    std::thread drainThread([&] {
        std::unique_lock lk(mock->mu);
        CHECK(mock->drainCv.wait_for(lk, std::chrono::seconds(2), [&] {
            return mock->drainMessages.load() > 0;
        }));
        lk.unlock();
        mock->firePendingEvent(METransformDrainComplete);
    });
    CHECK(enc.drain(200, &err));
    drainThread.join();
}

static ComPtr<IMFMediaType> makeVideoMediaType(const GUID& subtype, UINT32 w, UINT32 h,
                                               UINT32 bitrate = 0, UINT32 profile = 0) {
    ComPtr<IMFMediaType> t;
    CHECK(SUCCEEDED(MFCreateMediaType(&t)));
    CHECK(SUCCEEDED(t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)));
    if (subtype != GUID_NULL) CHECK(SUCCEEDED(t->SetGUID(MF_MT_SUBTYPE, subtype)));
    if (w > 0 && h > 0) CHECK(SUCCEEDED(MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, w, h)));
    if (bitrate > 0) CHECK(SUCCEEDED(t->SetUINT32(MF_MT_AVG_BITRATE, bitrate)));
    if (profile > 0) CHECK(SUCCEEDED(t->SetUINT32(MF_MT_MPEG2_PROFILE, profile)));
    return t;
}

static void testAsyncStreamChangeSelectsCompatibleCandidatePast16() {
    ComPtr<MockAsyncMft> mock;
    mock.Attach(new MockAsyncMft());
    mock->enforceStrictOutputContract = true;
    for (int i = 0; i < 16; ++i) {
        mock->availableOutputTypes.push_back(makeVideoMediaType(MFVideoFormat_HEVC, 1920, 1080));
    }
    // Index 16 is a partial H.264 candidate missing frame size and bitrate.
    mock->availableOutputTypes.push_back(makeVideoMediaType(MFVideoFormat_H264, 0, 0));
    mock->outputSteps.push_back({MF_E_TRANSFORM_STREAM_CHANGE, {}, 0, false, 0, false, false, 0});
    mock->outputSteps.push_back({S_OK, {0x11, 0x22}, 0, true, 0, false, false, 0});

    std::vector<uint8_t> nv12(64 * 64 * 3 / 2, 0x80);
    std::vector<std::vector<uint8_t>> packets;
    Encoder enc;
    enc.setPacketCallback([&](const EncodedPacket& p) {
        packets.emplace_back(p.data, p.data + p.size);
    });
    std::string err;
    CHECK(EncoderTestAccess::attachMock(enc, mock.Get(), 64, 64, 200, &err));
    auto configured = makeVideoMediaType(MFVideoFormat_H264, 64, 64, 4000000, 100);
    EncoderTestAccess::setConfiguredOutputType(enc, configured.Get());

    mock->firePendingEvent(METransformNeedInput);
    CHECK(enc.encodeNv12(nv12.data(), 0, true, &err));
    mock->firePendingEvent(METransformHaveOutput);
    CHECK(mock->getOutputAvailableTypeCalls.load() == 17);
    CHECK(mock->setOutputTypeCalls.load() == 1);
    CHECK(mock->lastSetOutputType != nullptr);
    UINT32 setW = 0, setH = 0, setBitrate = 0, setProfile = 0;
    CHECK(SUCCEEDED(MFGetAttributeSize(mock->lastSetOutputType.Get(), MF_MT_FRAME_SIZE, &setW, &setH)));
    CHECK(setW == 64 && setH == 64);
    CHECK(SUCCEEDED(mock->lastSetOutputType->GetUINT32(MF_MT_AVG_BITRATE, &setBitrate)) && setBitrate == 4000000);
    CHECK(SUCCEEDED(mock->lastSetOutputType->GetUINT32(MF_MT_MPEG2_PROFILE, &setProfile)) && setProfile == 100);

    mock->firePendingEvent(METransformHaveOutput);
    CHECK(mock->unexpectedProcessOutputCalls.load() == 0);
    CHECK(packets.size() == 1);
    CHECK(packets[0] == (std::vector<uint8_t>{0x11, 0x22}));
    CHECK(enc.waitPending(200, &err));
}

static void testAsyncStreamChangePreservesHdrColorAttributes() {
    ComPtr<MockAsyncMft> mock;
    mock.Attach(new MockAsyncMft());
    mock->enforceStrictOutputContract = true;
    auto wrongRange = makeVideoMediaType(MFVideoFormat_HEVC, 64, 64);
    CHECK(SUCCEEDED(wrongRange->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_0_255)));
    mock->availableOutputTypes.push_back(wrongRange);
    mock->availableOutputTypes.push_back(makeVideoMediaType(MFVideoFormat_HEVC, 0, 0));
    mock->outputSteps.push_back({MF_E_TRANSFORM_STREAM_CHANGE, {}, 0, false, 0, false, false, 0});
    mock->outputSteps.push_back({S_OK, {0x33}, 0, true, 0, false, false, 0});

    std::vector<uint8_t> nv12(64 * 64 * 3 / 2, 0x80);
    Encoder enc;
    std::string err;
    CHECK(EncoderTestAccess::attachMock(enc, mock.Get(), 64, 64, 200, &err));
    auto cfg = makeVideoMediaType(MFVideoFormat_HEVC, 64, 64);
    CHECK(SUCCEEDED(cfg->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT2020_10)));
    CHECK(SUCCEEDED(cfg->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT2020)));
    CHECK(SUCCEEDED(cfg->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_2084)));
    CHECK(SUCCEEDED(cfg->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235)));
    EncoderTestAccess::setConfiguredOutputType(enc, cfg.Get());

    mock->firePendingEvent(METransformNeedInput);
    CHECK(enc.encodeNv12(nv12.data(), 0, true, &err));
    mock->firePendingEvent(METransformHaveOutput);
    CHECK(mock->getOutputAvailableTypeCalls.load() == 2);
    CHECK(mock->setOutputTypeCalls.load() == 1);
    UINT32 val = 0;
    CHECK(SUCCEEDED(mock->lastSetOutputType->GetUINT32(MF_MT_YUV_MATRIX, &val)) && val == MFVideoTransferMatrix_BT2020_10);
    CHECK(SUCCEEDED(mock->lastSetOutputType->GetUINT32(MF_MT_VIDEO_PRIMARIES, &val)) && val == MFVideoPrimaries_BT2020);
    CHECK(SUCCEEDED(mock->lastSetOutputType->GetUINT32(MF_MT_TRANSFER_FUNCTION, &val)) && val == MFVideoTransFunc_2084);
    CHECK(SUCCEEDED(mock->lastSetOutputType->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &val)) && val == MFNominalRange_16_235);
    mock->firePendingEvent(METransformHaveOutput);
    CHECK(mock->unexpectedProcessOutputCalls.load() == 0);
    CHECK(enc.waitPending(200, &err));
}

static void testAsyncNoSampleAndStreamEndStatusHandling() {
    ComPtr<MockAsyncMft> mock;
    mock.Attach(new MockAsyncMft());
    mock->enforceStrictOutputContract = true;
    mock->outputSteps.push_back({S_OK, {}, 0, false, MFT_OUTPUT_DATA_BUFFER_NO_SAMPLE, false, false, 0});
    mock->outputSteps.push_back({S_OK, {0x55}, 0, true, MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE, false, false, 0});
    mock->outputSteps.push_back({S_OK, {}, 0, false, MFT_OUTPUT_DATA_BUFFER_STREAM_END, false, false, 0});

    std::vector<uint8_t> nv12(64 * 64 * 3 / 2, 0x80);
    std::vector<std::vector<uint8_t>> packets;
    Encoder enc;
    enc.setPacketCallback([&](const EncodedPacket& p) {
        packets.emplace_back(p.data, p.data + p.size);
    });
    std::string err;
    CHECK(EncoderTestAccess::attachMock(enc, mock.Get(), 64, 64, 200, &err));

    mock->firePendingEvent(METransformNeedInput);
    CHECK(enc.encodeNv12(nv12.data(), 0, true, &err));

    // NO_SAMPLE consumes one output event without emitting a packet or error.
    mock->firePendingEvent(METransformHaveOutput);
    CHECK(mock->processOutputCalls.load() == 1);
    CHECK(packets.empty());
    CHECK(EncoderTestAccess::pendingOutputs(enc) == 1);
    CHECK(!EncoderTestAccess::hasAsyncError(enc));

    // FORMAT_CHANGE (0x100) must not be confused with NO_SAMPLE (0x300).
    mock->firePendingEvent(METransformHaveOutput);
    CHECK(mock->processOutputCalls.load() == 2);
    CHECK(packets.size() == 1);
    CHECK(packets[0] == (std::vector<uint8_t>{0x55}));
    CHECK(EncoderTestAccess::pendingOutputs(enc) == 0);

    // STREAM_END (0x200) fails fast instead of being ignored as NO_SAMPLE.
    mock->firePendingEvent(METransformHaveOutput);
    CHECK(mock->processOutputCalls.load() == 3);
    CHECK(mock->unexpectedProcessOutputCalls.load() == 0);
    CHECK(EncoderTestAccess::hasAsyncError(enc));
}

static void testAsyncNormalOutputCallsProcessOutputOncePerEvent(bool providesSamples) {
    ComPtr<MockAsyncMft> mock;
    mock.Attach(new MockAsyncMft());
    mock->enforceStrictOutputContract = true;
    mock->providesSamples = providesSamples;
    mock->outputSteps.push_back({S_OK, {0x01, 0x02}, 0, true, 0, false, false, 0});
    mock->outputSteps.push_back({S_OK, {0x03, 0x04, 0x05}, 333333, false, 0, false, false, 0});

    std::vector<uint8_t> nv12(64 * 64 * 3 / 2, 0x80);
    std::vector<std::vector<uint8_t>> packets;
    std::vector<int64_t> ptsList;
    std::vector<bool> keyList;

    Encoder enc;
    enc.setPacketCallback([&](const EncodedPacket& p) {
        packets.emplace_back(p.data, p.data + p.size);
        ptsList.push_back(p.pts);
        keyList.push_back(p.key);
    });
    std::string err;
    CHECK(EncoderTestAccess::attachMock(enc, mock.Get(), 64, 64, 200, &err, providesSamples));

    mock->firePendingEvent(METransformNeedInput);
    CHECK(enc.encodeNv12(nv12.data(), 1000, true, &err));
    mock->firePendingEvent(METransformNeedInput);
    CHECK(enc.encodeNv12(nv12.data(), 4000, false, &err));

    mock->firePendingEvent(METransformHaveOutput);
    mock->firePendingEvent(METransformHaveOutput);

    CHECK(mock->processOutputCalls.load() == 2);
    CHECK(mock->unexpectedProcessOutputCalls.load() == 0);
    CHECK(packets.size() == 2);
    CHECK(packets[0] == (std::vector<uint8_t>{0x01, 0x02}));
    CHECK(packets[1] == (std::vector<uint8_t>{0x03, 0x04, 0x05}));
    CHECK(ptsList[0] == 1000);
    CHECK(ptsList[1] == 4000);
    CHECK(keyList[0]);
    CHECK(!keyList[1]);
    CHECK(enc.waitPending(200, &err));
}

static void testAsyncStreamChangeReconfigureFailureFailsFast() {
    ComPtr<MockAsyncMft> mock;
    mock.Attach(new MockAsyncMft());
    mock->enforceStrictOutputContract = true;
    mock->setOutputTypeHr = MF_E_INVALIDMEDIATYPE;
    mock->outputSteps.push_back({MF_E_TRANSFORM_STREAM_CHANGE, {}, 0, false, 0, false, false, 0});

    std::vector<uint8_t> nv12(64 * 64 * 3 / 2, 0x80);
    Encoder enc;
    std::string err;
    CHECK(EncoderTestAccess::attachMock(enc, mock.Get(), 64, 64, 200, &err));

    mock->firePendingEvent(METransformNeedInput);
    CHECK(enc.encodeNv12(nv12.data(), 0, true, &err));

    const int beginCallsBefore = mock->beginGetEventCalls.load();
    mock->firePendingEvent(METransformHaveOutput);
    CHECK(mock->processOutputCalls.load() == 1);
    CHECK(mock->beginGetEventCalls.load() == beginCallsBefore);
    CHECK(EncoderTestAccess::hasAsyncError(enc));

    const auto t0 = std::chrono::steady_clock::now();
    std::string waitErr;
    CHECK(!enc.waitPending(500, &waitErr));
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0);
    CHECK(elapsedMs.count() < 200);
    CHECK(waitErr.find("SetOutputType after stream change") != std::string::npos);
}

static void testAsyncRepeatedStreamChangeLoopFailsFast() {
    ComPtr<MockAsyncMft> mock;
    mock.Attach(new MockAsyncMft());
    mock->enforceStrictOutputContract = true;
    mock->repeatLastStep = true;
    mock->outputSteps.push_back({MF_E_TRANSFORM_STREAM_CHANGE, {}, 0, false, 0, false, false, 0});

    std::vector<uint8_t> nv12(64 * 64 * 3 / 2, 0x80);
    Encoder enc;
    std::string err;
    CHECK(EncoderTestAccess::attachMock(enc, mock.Get(), 64, 64, 200, &err));

    mock->firePendingEvent(METransformNeedInput);
    CHECK(enc.encodeNv12(nv12.data(), 0, true, &err));

    for (int i = 0; i < 8; ++i) {
        mock->firePendingEvent(METransformHaveOutput);
        CHECK(!EncoderTestAccess::hasAsyncError(enc));
    }
    mock->firePendingEvent(METransformHaveOutput);
    CHECK(EncoderTestAccess::hasAsyncError(enc));
    CHECK(mock->unexpectedProcessOutputCalls.load() == 0);
    CHECK(!enc.waitPending(200, &err));
}

static void testSyncStreamChangeRetriesImmediately() {
    ComPtr<MockAsyncMft> mock;
    mock.Attach(new MockAsyncMft());
    mock->providesSamples = false;
    mock->outputSteps.push_back({
        MF_E_TRANSFORM_STREAM_CHANGE, {}, 0, false, 0, true, false, 2 * 1024 * 1024
    });
    mock->outputSteps.push_back({
        S_OK, {0xAA, 0xBB, 0xCC}, 0, true, 0, false, false, 0
    });
    mock->outputSteps.push_back({MF_E_TRANSFORM_NEED_MORE_INPUT, {}, 0, false, 0, false, false, 0});

    std::vector<uint8_t> nv12(64 * 64 * 3 / 2, 0x80);
    std::vector<std::vector<uint8_t>> packets;
    Encoder enc;
    enc.setPacketCallback([&](const EncodedPacket& p) {
        packets.emplace_back(p.data, p.data + p.size);
    });
    EncoderTestAccess::attachSyncMock(enc, mock.Get(), 64, 64, false);

    std::string err;
    CHECK(enc.encodeNv12(nv12.data(), 1234, true, &err));
    CHECK(mock->processOutputCalls.load() == 3);
    CHECK(mock->getOutputAvailableTypeCalls.load() == 1);
    CHECK(mock->setOutputTypeCalls.load() == 1);
    CHECK(mock->getOutputStreamInfoCalls.load() == 1);
    CHECK(packets.size() == 1);
    CHECK(packets[0] == (std::vector<uint8_t>{0xAA, 0xBB, 0xCC}));
}

int main() {
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    CHECK(SUCCEEDED(comHr) || comHr == RPC_E_CHANGED_MODE);
    CHECK(SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE)));

    testHungInputCreditTimesOutAndDestroysFast();
    testHungOutputTimesOutAndDestroysFast();
    testLateCallbackAfterDestroyIsSafe();
    testHungProcessOutputDestroysAndCleansUpAfterUnblock();
    testAsyncStreamChangeWaitsForNextHaveOutput();
    testAsyncStreamChangeSelectsCompatibleCandidatePast16();
    testAsyncStreamChangePreservesHdrColorAttributes();
    testAsyncNoSampleAndStreamEndStatusHandling();
    testAsyncNormalOutputCallsProcessOutputOncePerEvent(false);
    testAsyncNormalOutputCallsProcessOutputOncePerEvent(true);
    testAsyncStreamChangeReconfigureFailureFailsFast();
    testAsyncRepeatedStreamChangeLoopFailsFast();
    testSyncStreamChangeRetriesImmediately();

    MFShutdown();
    if (SUCCEEDED(comHr)) CoUninitialize();
    std::printf("PASS test_encoder_async (%d checks)\n", g_checks.load());
    return 0;
}
