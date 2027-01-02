#pragma once

#include <cstdint>
#include <sys/select.h>
#include <sys/time.h>

#ifdef __PSP__
#include <pspkernel.h>
#else
#include <chrono>
#include <mutex>
#include <thread>
#endif

namespace rommpsp {

inline uint64_t pspNowMs() {
#ifdef __PSP__
    return static_cast<uint64_t>(sceKernelGetSystemTimeWide()) / 1000ULL;
#else
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
#endif
}

inline uint64_t pspSystemTick() {
#ifdef __PSP__
    return static_cast<uint64_t>(sceKernelGetSystemTimeWide());
#else
    return pspNowMs() * 1000ULL;
#endif
}

inline void pspSleepMs(uint32_t ms) {
#ifdef __PSP__
    sceKernelDelayThread(static_cast<SceUInt>(ms) * 1000u);
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
#endif
}

inline int pspWaitSocket(int fd, bool forWrite, int timeoutMs) {
    if (fd < 0) return -1;
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(fd, &fds);
    timeval tv{};
    int clamped = (timeoutMs < 0) ? 0 : timeoutMs;
    tv.tv_sec = clamped / 1000;
    tv.tv_usec = (clamped % 1000) * 1000;
    return ::select(fd + 1, forWrite ? nullptr : &fds, forWrite ? &fds : nullptr, nullptr, &tv);
}

class PspMutex {
public:
    PspMutex() = default;
    ~PspMutex() { destroy(); }

    PspMutex(const PspMutex&) = delete;
    PspMutex& operator=(const PspMutex&) = delete;

    void init(const char* name = "RomMtx") {
#ifdef __PSP__
        if (sema_ < 0) {
            sema_ = sceKernelCreateSema(name, 0, 1, 1, nullptr);
        }
#else
        (void)name;
#endif
    }

    void destroy() {
#ifdef __PSP__
        if (sema_ >= 0) {
            sceKernelDeleteSema(sema_);
            sema_ = -1;
        }
#endif
    }

    void lock() {
#ifdef __PSP__
        if (sema_ >= 0) sceKernelWaitSema(sema_, 1, nullptr);
#else
        mtx_.lock();
#endif
    }

    void unlock() {
#ifdef __PSP__
        if (sema_ >= 0) sceKernelSignalSema(sema_, 1);
#else
        mtx_.unlock();
#endif
    }

private:
#ifdef __PSP__
    SceUID sema_ = -1;
#else
    std::mutex mtx_;
#endif
};

class PspLockGuard {
public:
    explicit PspLockGuard(PspMutex& m) : m_(m) { m_.lock(); }
    ~PspLockGuard() { m_.unlock(); }
    PspLockGuard(const PspLockGuard&) = delete;
    PspLockGuard& operator=(const PspLockGuard&) = delete;
private:
    PspMutex& m_;
};

} // namespace rommpsp
