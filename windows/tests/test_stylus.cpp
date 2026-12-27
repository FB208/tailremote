#include "../host/rtc/Input.h"
#include "../host/input/Stylus.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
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

namespace {

struct RecordedPen {
    std::mutex mu;
    std::vector<POINTER_TYPE_INFO> events;
    static void callback(void* ctx, const POINTER_TYPE_INFO& info) {
        auto* self = static_cast<RecordedPen*>(ctx);
        std::lock_guard lock(self->mu);
        self->events.push_back(info);
    }
    void clear() {
        std::lock_guard lock(mu);
        events.clear();
    }
    std::vector<POINTER_TYPE_INFO> snapshot() {
        std::lock_guard lock(mu);
        return events;
    }
};

struct RecordedInput {
    std::vector<INPUT> events;
    static void callback(void* ctx, UINT count, const INPUT* evs) {
        auto* self = static_cast<RecordedInput*>(ctx);
        for (UINT i = 0; i < count; ++i) self->events.push_back(evs[i]);
    }
    void clear() { events.clear(); }
};

void writeLE16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void writeLE32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

std::vector<uint8_t> makePen(uint8_t phase, bool barrel, bool eraser, bool hasHoverTilt,
                             bool hasRoll, uint16_t x, uint16_t y, uint16_t pressure,
                             int16_t tiltX, int16_t tiltY, uint16_t azimuth,
                             uint16_t roll, uint32_t seq) {
    std::vector<uint8_t> b(20, 0);
    b[0] = 0x09u;
    b[1] = static_cast<uint8_t>((phase & 0x03u)
        | (barrel ? 0x04u : 0u)
        | (eraser ? 0x08u : 0u)
        | (hasHoverTilt ? 0x10u : 0u)
        | (hasRoll ? 0x20u : 0u));
    writeLE16(b.data() + 2, x);
    writeLE16(b.data() + 4, y);
    writeLE16(b.data() + 6, pressure);
    writeLE16(b.data() + 8, static_cast<uint16_t>(tiltX));
    writeLE16(b.data() + 10, static_cast<uint16_t>(tiltY));
    writeLE16(b.data() + 12, azimuth);
    writeLE16(b.data() + 14, roll);
    writeLE32(b.data() + 16, seq);
    return b;
}

std::vector<uint8_t> makeMouseMove(uint16_t x, uint16_t y, uint32_t seq) {
    std::vector<uint8_t> b(10, 0);
    b[0] = 0x01u;
    writeLE16(b.data() + 2, x);
    writeLE16(b.data() + 4, y);
    writeLE32(b.data() + 6, seq);
    return b;
}

void testWireDecodeAndMapping() {
    CHECK(stylusSupported());

    PenFrame decoded{};
    auto valid = makePen(1, true, true, true, true, 0x8000u, 0xFFFFu, 65535u, -4500, 6000, 18000u, 27000u, 42u);
    CHECK(decodePenFrame(valid.data(), valid.size(), decoded));
    CHECK(decoded.phase == 1 && decoded.barrel && decoded.eraser && decoded.hasHoverTilt && decoded.hasRoll);
    CHECK(decoded.x == 0x8000u && decoded.y == 0xFFFFu && decoded.pressure == 65535u);
    CHECK(decoded.tiltX == -4500 && decoded.tiltY == 6000 && decoded.azimuth == 18000u && decoded.roll == 27000u);
    CHECK(decoded.seq == 42u);

    CHECK(!decodePenFrame(nullptr, 20, decoded));
    CHECK(!decodePenFrame(valid.data(), 19, decoded));
    CHECK(!decodePenFrame(valid.data(), 21, decoded));

    RecordedInput mouseSink;
    RecordedPen penSink;
    Input input(RECT{100, 200, 2020, 1280}, &RecordedInput::callback, &mouseSink,
                &RecordedPen::callback, &penSink);
    input.setStylusTimeoutMs(0);

    auto h0 = makePen(0, false, false, false, false, 0, 0, 1234u, 4500, -4500, 0, 9000, 1);
    input.receiveBinary(h0.data(), h0.size());
    CHECK(penSink.events.size() == 1);
    CHECK(penSink.events[0].type == PT_PEN);
    CHECK(penSink.events[0].penInfo.pointerInfo.pointerType == PT_PEN);
    CHECK(penSink.events[0].penInfo.pointerInfo.pointerId == 1u);
    CHECK(penSink.events[0].penInfo.pointerInfo.ptPixelLocation.x == 100);
    CHECK(penSink.events[0].penInfo.pointerInfo.ptPixelLocation.y == 200);
    CHECK(penSink.events[0].penInfo.pointerInfo.pointerFlags == (POINTER_FLAG_INRANGE | POINTER_FLAG_UPDATE));
    CHECK(penSink.events[0].penInfo.pressure == 0u);
    CHECK(penSink.events[0].penInfo.tiltX == 0 && penSink.events[0].penInfo.tiltY == 0);
    CHECK((penSink.events[0].penInfo.penMask & PEN_MASK_ROTATION) == 0);

    penSink.clear();
    auto d1 = makePen(1, true, false, true, true, 65535u, 65535u, 32768u, -15000, 15000, 0, 13525u, 2);
    input.receiveBinary(d1.data(), d1.size());
    CHECK(penSink.events.size() == 1);
    CHECK(penSink.events[0].penInfo.pointerInfo.ptPixelLocation.x == 2019);
    CHECK(penSink.events[0].penInfo.pointerInfo.ptPixelLocation.y == 1279);
    CHECK(penSink.events[0].penInfo.pointerInfo.pointerFlags ==
          (POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT | POINTER_FLAG_DOWN));
    CHECK(penSink.events[0].penInfo.penFlags == PEN_FLAG_BARREL);
    CHECK((penSink.events[0].penInfo.penMask & PEN_MASK_ROTATION) != 0);
    CHECK(penSink.events[0].penInfo.pressure == 512u);
    CHECK(penSink.events[0].penInfo.tiltX == -90 && penSink.events[0].penInfo.tiltY == 90);
    CHECK(penSink.events[0].penInfo.rotation == 135u);

    penSink.clear();
    auto m2 = makePen(2, false, false, false, true, 32768u, 32768u, 65535u, -3000, 4500, 0, 35999u, 3);
    auto u3 = makePen(3, false, false, false, false, 32768u, 32768u, 999u, 0, 0, 0, 0, 4);
    input.receiveBinary(m2.data(), m2.size());
    input.receiveBinary(u3.data(), u3.size());
    CHECK(penSink.events.size() == 2);
    CHECK(penSink.events[0].penInfo.pointerInfo.pointerFlags ==
          (POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT | POINTER_FLAG_UPDATE));
    CHECK(penSink.events[0].penInfo.pressure == 1024u);
    CHECK(penSink.events[0].penInfo.tiltX == -30 && penSink.events[0].penInfo.tiltY == 45);
    CHECK(penSink.events[0].penInfo.rotation == 0u);
    CHECK(penSink.events[1].penInfo.pointerInfo.pointerFlags == (POINTER_FLAG_INRANGE | POINTER_FLAG_UP));
    CHECK(penSink.events[1].penInfo.pressure == 0u);

    penSink.clear();
    auto eh = makePen(0, false, true, true, false, 1000u, 1000u, 0, 1000, -1000, 0, 0, 5);
    input.receiveBinary(eh.data(), eh.size());
    CHECK(penSink.events.size() == 2);
    CHECK(penSink.events[0].penInfo.pointerInfo.pointerFlags == POINTER_FLAG_NONE);
    CHECK(penSink.events[1].penInfo.pointerInfo.pointerFlags == (POINTER_FLAG_INRANGE | POINTER_FLAG_UPDATE));
    CHECK(penSink.events[1].penInfo.penFlags == PEN_FLAG_INVERTED);

    penSink.clear();
    auto ed = makePen(1, false, true, false, false, 1000u, 1000u, 65535u, 0, 0, 0, 0, 6);
    input.receiveBinary(ed.data(), ed.size());
    CHECK(penSink.events.size() == 1);
    CHECK(penSink.events[0].penInfo.penFlags == (PEN_FLAG_ERASER | PEN_FLAG_INVERTED));

    penSink.clear();
    mouseSink.clear();
    auto mm = makeMouseMove(16384u, 16384u, 1u);
    input.receiveBinary(mm.data(), mm.size());
    CHECK(penSink.events.empty());
    CHECK(mouseSink.events.empty());
    auto upEraser = makePen(3, false, true, false, false, 1000u, 1000u, 0, 0, 0, 0, 0, 7);
    input.receiveBinary(upEraser.data(), upEraser.size());
    CHECK(penSink.events.size() == 1);
    mm = makeMouseMove(16384u, 16384u, 2u);
    input.receiveBinary(mm.data(), mm.size());
    CHECK(penSink.events.size() == 2);
    CHECK(penSink.events[0].penInfo.pointerInfo.pointerFlags == (POINTER_FLAG_INRANGE | POINTER_FLAG_UP));
    CHECK(penSink.events[1].penInfo.pointerInfo.pointerFlags == POINTER_FLAG_NONE);
    CHECK(mouseSink.events.size() == 1);

    // Subsequent mouse move is a no-op on stylus, and stale pen hover seq=6 is still dropped
    penSink.clear();
    auto mm2 = makeMouseMove(20000u, 20000u, 3u);
    input.receiveBinary(mm2.data(), mm2.size());
    CHECK(penSink.events.empty());

    auto staleHover = makePen(0, false, false, false, false, 1000u, 1000u, 0, 0, 0, 0, 0, 6);
    input.receiveBinary(staleHover.data(), staleHover.size());
    CHECK(penSink.events.empty());
}

void testSequenceWraparoundTimeoutAndReleaseHygiene() {
    RecordedPen penSink;
    Input input(RECT{0, 0, 1920, 1080}, nullptr, nullptr, &RecordedPen::callback, &penSink);
    input.setStylusTimeoutMs(40);

    auto d0 = makePen(1, false, false, false, false, 1000u, 1000u, 40000u, 0, 0, 0, 0, 0xFFFFFFFFu);
    input.receiveBinary(d0.data(), d0.size());
    CHECK(penSink.snapshot().size() == 1);

    penSink.clear();
    auto stale = makePen(2, false, false, false, false, 500u, 500u, 20000u, 0, 0, 0, 0, 0xFFFFFFFEu);
    input.receiveBinary(stale.data(), stale.size());
    CHECK(penSink.snapshot().empty());

    auto wrapMove = makePen(2, false, false, false, false, 2000u, 2000u, 50000u, 0, 0, 0, 0, 2u);
    input.receiveBinary(wrapMove.data(), wrapMove.size());
    CHECK(penSink.snapshot().size() == 1);

    penSink.clear();
    auto stale1 = makePen(2, false, false, false, false, 500u, 500u, 20000u, 0, 0, 0, 0, 1u);
    input.receiveBinary(stale1.data(), stale1.size());
    CHECK(penSink.snapshot().empty());

    auto up1 = makePen(3, false, false, false, false, 2000u, 2000u, 0u, 0, 0, 0u, 0u, 1u);
    input.receiveBinary(up1.data(), up1.size());
    auto evs = penSink.snapshot();
    CHECK(evs.size() == 1);
    CHECK(evs[0].penInfo.pointerInfo.pointerFlags == (POINTER_FLAG_INRANGE | POINTER_FLAG_UP));

    penSink.clear();
    auto dupHover = makePen(0, false, false, false, false, 2000u, 2000u, 0u, 0, 0, 0u, 0u, 2u);
    input.receiveBinary(dupHover.data(), dupHover.size());
    CHECK(penSink.snapshot().empty());

    Sleep(140);
    evs = penSink.snapshot();
    CHECK(evs.size() == 1);
    CHECK(evs[0].penInfo.pointerInfo.pointerFlags == POINTER_FLAG_NONE);

    // Disable timeout for deterministic release() / seq-reset checks
    input.setStylusTimeoutMs(0);
    penSink.clear();
    auto d10 = makePen(1, false, false, false, false, 3000u, 3000u, 60000u, 0, 0, 0, 0, 10u);
    input.receiveBinary(d10.data(), d10.size());
    penSink.clear();
    input.release();
    evs = penSink.snapshot();
    CHECK(evs.size() == 2);
    CHECK(evs[0].penInfo.pointerInfo.pointerFlags == (POINTER_FLAG_INRANGE | POINTER_FLAG_UP));
    CHECK(evs[0].penInfo.pressure == 0u);
    CHECK(evs[1].penInfo.pointerInfo.pointerFlags == POINTER_FLAG_NONE);

    // Full release() resets sequence tracking so seq=1 hover is accepted on reconnect
    penSink.clear();
    auto hReconnect = makePen(0, false, false, false, false, 1000u, 1000u, 0u, 0, 0, 0u, 0u, 1u);
    input.receiveBinary(hReconnect.data(), hReconnect.size());
    CHECK(penSink.snapshot().size() == 1);

    penSink.clear();
    input.release();
    CHECK(penSink.snapshot().size() == 1);
    penSink.clear();
    input.release();
    CHECK(penSink.snapshot().empty());

    auto d4 = makePen(1, false, false, false, false, 4000u, 4000u, 60000u, 0, 0, 0, 0, 4u);
    input.receiveBinary(d4.data(), d4.size());
    penSink.clear();
    input.setBounds(RECT{1920, 0, 3840, 1080});
    evs = penSink.snapshot();
    CHECK(evs.size() == 2);
    CHECK(evs[0].penInfo.pointerInfo.pointerFlags == (POINTER_FLAG_INRANGE | POINTER_FLAG_UP));
    CHECK(evs[1].penInfo.pointerInfo.pointerFlags == POINTER_FLAG_NONE);
}

struct LiveWmCapture {
    std::vector<UINT> msgs;
    std::vector<POINTER_PEN_INFO> infos;
};

LRESULT CALLBACK livePenWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_POINTERENTER || msg == WM_POINTERLEAVE ||
        msg == WM_POINTERDOWN || msg == WM_POINTERUP || msg == WM_POINTERUPDATE) {
        auto* cap = reinterpret_cast<LiveWmCapture*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (cap) {
            POINTER_PEN_INFO ppi{};
            if (GetPointerPenInfo(GET_POINTERID_WPARAM(wp), &ppi)) {
                cap->msgs.push_back(msg);
                cap->infos.push_back(ppi);
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void pumpLiveMessages(DWORD ms) {
    const ULONGLONG deadline = GetTickCount64() + ms;
    MSG msg{};
    while (GetTickCount64() < deadline) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(5);
    }
}

void testLiveSyntheticPenInjection() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = livePenWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"TailRemoteStylusLiveTest";
    RegisterClassW(&wc);

    LiveWmCapture cap;
    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST, wc.lpszClassName, L"TailRemote Stylus Live Test",
        WS_POPUP | WS_VISIBLE, 100, 100, 400, 400,
        nullptr, nullptr, wc.hInstance, nullptr);
    CHECK(hwnd != nullptr);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&cap));
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    pumpLiveMessages(60);

    Input input(RECT{100, 100, 500, 500});
    input.setStylusTimeoutMs(50);

    // 1. Hover -> Down -> Move -> Up, then let inactivity timer deliver real WM_POINTERLEAVE!
    auto h = makePen(0, false, false, true, false, 32768u, 32768u, 0, 1500, -2000, 0, 0, 1);
    input.receiveBinary(h.data(), h.size());
    pumpLiveMessages(20);

    auto d = makePen(1, true, false, true, true, 32768u, 32768u, 32768u, 1500, -2000, 0, 9000u, 2);
    input.receiveBinary(d.data(), d.size());
    pumpLiveMessages(20);

    auto m = makePen(2, true, false, true, true, 40000u, 40000u, 65535u, -3000, 4500, 0, 18000u, 3);
    input.receiveBinary(m.data(), m.size());
    pumpLiveMessages(20);

    auto u = makePen(3, false, false, false, false, 40000u, 40000u, 0, 0, 0, 0, 0, 4);
    input.receiveBinary(u.data(), u.size());
    pumpLiveMessages(140);

    bool sawEnter = false, sawDown = false, sawContact1024 = false, sawUp = false, sawTimerLeave = false;
    for (size_t i = 0; i < cap.msgs.size(); ++i) {
        if (cap.msgs[i] == WM_POINTERENTER) sawEnter = true;
        if (cap.msgs[i] == WM_POINTERDOWN) {
            sawDown = true;
            CHECK(cap.infos[i].pressure == 512u);
            CHECK((cap.infos[i].penFlags & PEN_FLAG_BARREL) != 0);
            CHECK(cap.infos[i].rotation == 90u);
        }
        if (cap.msgs[i] == WM_POINTERUPDATE && cap.infos[i].pressure == 1024u) {
            sawContact1024 = true;
            CHECK(cap.infos[i].tiltX == -30 && cap.infos[i].tiltY == 45);
            CHECK(cap.infos[i].rotation == 180u);
        }
        if (cap.msgs[i] == WM_POINTERUP) sawUp = true;
        if (cap.msgs[i] == WM_POINTERLEAVE) sawTimerLeave = true;
    }
    CHECK(sawEnter && sawDown && sawContact1024 && sawUp && sawTimerLeave);

    // 2. Leave pen down and call release() to prove mid-stroke disconnect synthesizes WM_POINTERUP + WM_POINTERLEAVE
    cap.msgs.clear();
    cap.infos.clear();
    input.setStylusTimeoutMs(5000);
    auto d2 = makePen(1, false, false, false, false, 32768u, 32768u, 49152u, 0, 0, 0, 0, 5);
    input.receiveBinary(d2.data(), d2.size());
    pumpLiveMessages(25);
    input.release();
    pumpLiveMessages(40);

    DestroyWindow(hwnd);

    bool sawReleaseUp = false, sawReleaseLeave = false;
    for (UINT msg : cap.msgs) {
        if (msg == WM_POINTERUP) sawReleaseUp = true;
        if (msg == WM_POINTERLEAVE) sawReleaseLeave = true;
    }
    CHECK(sawReleaseUp && sawReleaseLeave);
}

} // namespace

int main(int argc, char** argv) {
    testWireDecodeAndMapping();
    testSequenceWraparoundTimeoutAndReleaseHygiene();
    if (argc > 1 && std::strcmp(argv[1], "--live") == 0) {
        testLiveSyntheticPenInjection();
        std::printf("PASS test_stylus + --live (%d checks)\n", g_checks);
    } else {
        std::printf("PASS test_stylus (%d checks)\n", g_checks);
    }
    return 0;
}
