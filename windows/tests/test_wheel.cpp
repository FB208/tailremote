#include "rtc/Input.h"
#include <cstdio>
#include <cstring>
#include <vector>
#include <mutex>
#include <thread>

namespace {
std::vector<LONG> vertical, horizontal;
std::mutex eventsMutex;
HANDLE eventRecorded = nullptr;
LRESULT CALLBACK mouseHook(int code, WPARAM message, LPARAM value) {
    if (code == HC_ACTION) {
        const auto* event = reinterpret_cast<const MSLLHOOKSTRUCT*>(value);
        if (event->flags & LLMHF_INJECTED) {
            bool recorded = false;
            {
                std::lock_guard lock(eventsMutex);
                const LONG delta = static_cast<SHORT>(HIWORD(event->mouseData));
                if (message == WM_MOUSEWHEEL) {
                    vertical.push_back(delta);
                    recorded = true;
                }
                if (message == WM_MOUSEHWHEEL) {
                    horizontal.push_back(delta);
                    recorded = true;
                }
            }
            if (recorded && eventRecorded) SetEvent(eventRecorded);
        }
    }
    return CallNextHookEx(nullptr, code, message, value);
}
void pump(size_t expectedCount) {
    const auto deadline = GetTickCount64() + 100;
    for (;;) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        {
            std::lock_guard lock(eventsMutex);
            if (vertical.size() + horizontal.size() >= expectedCount) return;
        }
        const auto now = GetTickCount64();
        if (now >= deadline) return;
        const DWORD remaining = static_cast<DWORD>(deadline - now);
        MsgWaitForMultipleObjects(1, &eventRecorded, FALSE, remaining, QS_ALLINPUT);
    }
}
}
int main() {
    eventRecorded = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD hookThreadId = 0;
    bool installed = false;
    std::thread observer([&] {
        hookThreadId = GetCurrentThreadId();
        MSG message{};
        PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
        HHOOK hook = SetWindowsHookExW(WH_MOUSE_LL, mouseHook, GetModuleHandleW(nullptr), 0);
        installed = hook != nullptr;
        SetEvent(ready);
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (hook) UnhookWindowsHookEx(hook);
    });
    WaitForSingleObject(ready, INFINITE);
    CloseHandle(ready);
    tv::Input input(RECT{0, 0, 1920, 1080});
    auto sendPacket = [&](float dx, float dy) {
        uint8_t packet[15]{0x04, 0, 1};
        std::memcpy(packet + 7, &dx, sizeof(dx));
        std::memcpy(packet + 11, &dy, sizeof(dy));
        input.receiveBinary(packet, sizeof(packet));
    };
    auto send = [&](float dx, float dy) {
        size_t expected = 0;
        {
            std::lock_guard lock(eventsMutex);
            expected = vertical.size() + horizontal.size() + 1;
        }
        sendPacket(dx, dy);
        pump(expected);
    };
    send(0, 100);
    send(0, -100);
    send(100, 0);
    send(-100, 0);
    std::unique_lock lock(eventsMutex);
    bool ok = installed && vertical == std::vector<LONG>{-WHEEL_DELTA, WHEEL_DELTA} &&
              horizontal == std::vector<LONG>{WHEEL_DELTA, -WHEEL_DELTA};
    if (!ok) {
        for (auto delta : vertical) std::printf("vertical: %ld\n", delta);
        for (auto delta : horizontal) std::printf("horizontal: %ld\n", delta);
    }
    vertical.clear();
    horizontal.clear();
    lock.unlock();
    for (int i = 0; i < 10; ++i) sendPacket(0, 0.25f);
    pump(3);
    for (int i = 0; i < 10; ++i) sendPacket(0.25f, 0);
    pump(6);
    lock.lock();
    LONG sumX = 0, sumY = 0;
    for (auto delta : vertical) sumY += delta;
    for (auto delta : horizontal) sumX += delta;
    ok = ok && sumX == 3 && sumY == -3;
    for (auto delta : vertical) ok = ok && delta == -1;
    for (auto delta : horizontal) ok = ok && delta == 1;
    if (!ok) {
        std::printf("fractional totals: %ld %ld\n", sumX, sumY);
        for (auto delta : vertical) std::printf("fractional vertical: %ld\n", delta);
        for (auto delta : horizontal) std::printf("fractional horizontal: %ld\n", delta);
    }
    lock.unlock();
    PostThreadMessageW(hookThreadId, WM_QUIT, 0, 0);
    observer.join();
    CloseHandle(eventRecorded);
    eventRecorded = nullptr;
    std::printf("%s: real Windows wheel injection\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
