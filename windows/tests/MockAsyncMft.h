#pragma once
#include "../host/media/Encoder.h"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <objbase.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>

namespace tv {

class MockAsyncMft final : public IMFTransform, public IMFMediaEventGenerator, public IMFShutdown {
public:
    struct OutputStep {
        HRESULT hr = MF_E_TRANSFORM_NEED_MORE_INPUT;
        std::vector<uint8_t> payload;
        LONGLONG sampleTime = 0;
        bool cleanPoint = false;
        DWORD outStatus = 0;
        bool updateStreamInfo = false;
        bool nextProvidesSamples = false;
        DWORD nextOutBufferSize = 1024 * 1024;
    };

    std::atomic<ULONG> refs{1};
    std::mutex mu;
    ComPtr<IMFAsyncCallback> pendingCallback;
    ComPtr<IUnknown> pendingState;
    MediaEventType nextEvent = MEUnknown;
    bool hasNextEvent = false;
    bool enforceStrictOutputContract = false;
    int availableOutputEvents = 0;
    std::deque<OutputStep> outputSteps;
    bool repeatLastStep = false;
    HRESULT setOutputTypeHr = S_OK;
    bool providesSamples = false;
    DWORD outBufferSize = 1024 * 1024;
    std::vector<ComPtr<IMFMediaType>> availableOutputTypes;
    ComPtr<IMFMediaType> lastSetOutputType;
    std::condition_variable drainCv;

    std::atomic<int> beginGetEventCalls{0};
    std::atomic<int> endGetEventCalls{0};
    std::atomic<int> processInputCalls{0};
    std::atomic<int> processOutputCalls{0};
    std::atomic<int> unexpectedProcessOutputCalls{0};
    std::atomic<int> getOutputAvailableTypeCalls{0};
    std::atomic<int> setOutputTypeCalls{0};
    std::atomic<int> getOutputStreamInfoCalls{0};
    std::atomic<int> drainMessages{0};
    std::atomic<int> shutdownCalls{0};

    std::mutex blockMu;
    std::condition_variable blockCv;
    bool blockProcessOutput = false;
    bool enteredProcessOutput = false;
    bool releaseProcessOutput = false;

    void firePendingEvent(MediaEventType type) {
        ComPtr<IMFAsyncCallback> cb;
        ComPtr<IUnknown> state;
        {
            std::lock_guard lk(mu);
            cb = std::move(pendingCallback);
            state = std::move(pendingState);
            nextEvent = type;
            hasNextEvent = true;
            if (type == METransformHaveOutput) ++availableOutputEvents;
        }
        if (!cb) return;
        ComPtr<IMFAsyncResult> ar;
        if (FAILED(MFCreateAsyncResult(nullptr, cb.Get(), state.Get(), &ar))) {
            std::fprintf(stderr, "FAIL MockAsyncMft: MFCreateAsyncResult failed\n");
            std::exit(1);
        }
        cb->Invoke(ar.Get());
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == __uuidof(IMFTransform)) {
            *ppv = static_cast<IMFTransform*>(this);
        } else if (riid == __uuidof(IMFMediaEventGenerator)) {
            *ppv = static_cast<IMFMediaEventGenerator*>(this);
        } else if (riid == __uuidof(IMFShutdown)) {
            *ppv = static_cast<IMFShutdown*>(this);
        } else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return refs.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = refs.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }

    HRESULT STDMETHODCALLTYPE GetEvent(DWORD, IMFMediaEvent**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback* cb, IUnknown* state) override {
        if (!cb) return E_POINTER;
        ++beginGetEventCalls;
        std::lock_guard lk(mu);
        pendingCallback = cb;
        pendingState = state;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult*, IMFMediaEvent** outEvent) override {
        if (!outEvent) return E_POINTER;
        ++endGetEventCalls;
        MediaEventType type = MEUnknown;
        {
            std::lock_guard lk(mu);
            if (!hasNextEvent) return MF_E_NO_EVENTS_AVAILABLE;
            type = nextEvent;
            hasNextEvent = false;
        }
        return MFCreateMediaEvent(type, GUID_NULL, S_OK, nullptr, outEvent);
    }
    HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType, REFGUID, HRESULT, const PROPVARIANT*) override {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE Shutdown() override {
        ++shutdownCalls;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetShutdownStatus(MFSHUTDOWN_STATUS* status) override {
        if (!status) return E_POINTER;
        *status = shutdownCalls.load() > 0 ? MFSHUTDOWN_COMPLETED : MFSHUTDOWN_INITIATED;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetStreamLimits(DWORD*, DWORD*, DWORD*, DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetStreamCount(DWORD* in, DWORD* out) override {
        if (in) *in = 1;
        if (out) *out = 1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamIDs(DWORD, DWORD*, DWORD, DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetInputStreamInfo(DWORD, MFT_INPUT_STREAM_INFO*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetOutputStreamInfo(DWORD, MFT_OUTPUT_STREAM_INFO* info) override {
        if (!info) return E_POINTER;
        ++getOutputStreamInfoCalls;
        std::lock_guard lk(mu);
        info->dwFlags = providesSamples ? MFT_OUTPUT_STREAM_PROVIDES_SAMPLES : 0;
        info->cbSize = outBufferSize;
        info->cbAlignment = 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAttributes(IMFAttributes**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetInputStreamAttributes(DWORD, IMFAttributes**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetOutputStreamAttributes(DWORD, IMFAttributes**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DeleteInputStream(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE AddInputStreams(DWORD, DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetInputAvailableType(DWORD, DWORD, IMFMediaType**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetOutputAvailableType(DWORD, DWORD typeIdx, IMFMediaType** outType) override {
        if (!outType) return E_POINTER;
        ++getOutputAvailableTypeCalls;
        std::lock_guard lk(mu);
        if (!availableOutputTypes.empty()) {
            if (typeIdx >= availableOutputTypes.size()) return MF_E_NO_MORE_TYPES;
            *outType = availableOutputTypes[typeIdx].Get();
            (*outType)->AddRef();
            return S_OK;
        }
        if (typeIdx > 0) return MF_E_NO_MORE_TYPES;
        return MFCreateMediaType(outType);
    }
    HRESULT STDMETHODCALLTYPE SetInputType(DWORD, IMFMediaType*, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetOutputType(DWORD, IMFMediaType* type, DWORD) override {
        ++setOutputTypeCalls;
        std::lock_guard lk(mu);
        if (SUCCEEDED(setOutputTypeHr)) lastSetOutputType = type;
        return setOutputTypeHr;
    }
    HRESULT STDMETHODCALLTYPE GetInputCurrentType(DWORD, IMFMediaType**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetOutputCurrentType(DWORD, IMFMediaType**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetInputStatus(DWORD, DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetOutputStatus(DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetOutputBounds(LONGLONG, LONGLONG) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE ProcessEvent(DWORD, IMFMediaEvent*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ProcessMessage(MFT_MESSAGE_TYPE msg, ULONG_PTR) override {
        if (msg == MFT_MESSAGE_COMMAND_DRAIN) {
            {
                std::lock_guard lk(mu);
                ++drainMessages;
            }
            drainCv.notify_all();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ProcessInput(DWORD, IMFSample*, DWORD) override {
        ++processInputCalls;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ProcessOutput(DWORD, DWORD count, MFT_OUTPUT_DATA_BUFFER* outBufs, DWORD* status) override {
        if (status) *status = 0;
        {
            std::unique_lock lk(blockMu);
            if (blockProcessOutput) {
                enteredProcessOutput = true;
                blockCv.notify_all();
                blockCv.wait(lk, [&] { return releaseProcessOutput; });
            }
        }
        ++processOutputCalls;
        OutputStep step{};
        bool useMftSamples = false;
        {
            std::lock_guard lk(mu);
            if (enforceStrictOutputContract) {
                if (availableOutputEvents <= 0) {
                    ++unexpectedProcessOutputCalls;
                    return E_UNEXPECTED;
                }
                --availableOutputEvents;
            }
            if (!outputSteps.empty()) {
                step = outputSteps.front();
                if (!repeatLastStep || outputSteps.size() > 1) outputSteps.pop_front();
            }
            if (step.hr == MF_E_TRANSFORM_STREAM_CHANGE && step.updateStreamInfo) {
                providesSamples = step.nextProvidesSamples;
                outBufferSize = step.nextOutBufferSize;
            }
            useMftSamples = providesSamples;
        }
        if (FAILED(step.hr)) return step.hr;
        if (!outBufs || count == 0) return E_INVALIDARG;
        outBufs[0].dwStatus = step.outStatus;
        const DWORD baseStatus = step.outStatus & ~MFT_OUTPUT_DATA_BUFFER_INCOMPLETE;
        if (baseStatus == MFT_OUTPUT_DATA_BUFFER_NO_SAMPLE || baseStatus == MFT_OUTPUT_DATA_BUFFER_STREAM_END) {
            return S_OK;
        }

        ComPtr<IMFSample> sample;
        ComPtr<IMFMediaBuffer> buffer;
        if (useMftSamples) {
            HRESULT hr = MFCreateSample(&sample);
            if (FAILED(hr)) return hr;
            hr = MFCreateMemoryBuffer(std::max<DWORD>(static_cast<DWORD>(step.payload.size()), 64u), &buffer);
            if (FAILED(hr)) return hr;
            hr = sample->AddBuffer(buffer.Get());
            if (FAILED(hr)) return hr;
        } else {
            if (!outBufs[0].pSample) return E_INVALIDARG;
            sample = outBufs[0].pSample;
            HRESULT hr = sample->GetBufferByIndex(0, &buffer);
            if (FAILED(hr)) return hr;
        }
        BYTE* dst = nullptr;
        DWORD maxLen = 0;
        HRESULT hr = buffer->Lock(&dst, &maxLen, nullptr);
        if (FAILED(hr)) return hr;
        if (step.payload.size() > maxLen) {
            buffer->Unlock();
            return E_FAIL;
        }
        if (!step.payload.empty()) std::memcpy(dst, step.payload.data(), step.payload.size());
        buffer->Unlock();
        buffer->SetCurrentLength(static_cast<DWORD>(step.payload.size()));
        sample->SetSampleTime(step.sampleTime);
        sample->SetUINT32(MFSampleExtension_CleanPoint, step.cleanPoint ? 1u : 0u);
        if (useMftSamples) outBufs[0].pSample = sample.Detach();
        return S_OK;
    }
};

} // namespace tv
