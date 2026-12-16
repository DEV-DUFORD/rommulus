// frame_scheduler.h — fixed-rate, low-latency pacing for the emulation thread.
#pragma once

#include <algorithm>
#include <chrono>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace romm {

class FrameScheduler {
public:
    explicit FrameScheduler(double fps) { setFps(fps); }

    void setFps(double fps) {
        fps_ = fps;
        frameDuration_ = std::chrono::duration<double>(1.0 / fps);
        estimatedWorkDuration_ = frameDuration_ * 0.5;
        nextFrameTime_ = std::chrono::steady_clock::now();
    }

    // Called immediately before retro_run(). Delays input polling and frame
    // production within the current interval while retaining enough measured
    // headroom for the core to finish. This reduces the age of input in the
    // presented frame without changing emulation speed.
    void waitForNextFrame(
        bool resetIfBehind = true,
        std::chrono::steady_clock::duration maxCatchUpDebt =
            std::chrono::steady_clock::duration::zero()) {
        auto now = std::chrono::steady_clock::now();
        const auto duration =
            std::chrono::duration_cast<std::chrono::steady_clock::duration>(frameDuration_);

        if (resetIfBehind && now - nextFrameTime_ > duration) {
            nextFrameTime_ = now;
        } else if (!resetIfBehind &&
                   maxCatchUpDebt > std::chrono::steady_clock::duration::zero() &&
                   now - nextFrameTime_ > maxCatchUpDebt) {
            nextFrameTime_ = now - maxCatchUpDebt;
        }

        const auto availableHeadroom = frameDuration_ - estimatedWorkDuration_ - safetyMargin_;
        const auto frameDelay = availableHeadroom > std::chrono::duration<double>::zero()
            ? std::min(availableHeadroom, maxFrameDelay_)
            : std::chrono::duration<double>::zero();
        const auto delayedStart = nextFrameTime_ +
            std::chrono::duration_cast<std::chrono::steady_clock::duration>(frameDelay);
        if (now < delayedStart) {
            sleepUntilPrecise(delayedStart);
        }
        nextFrameTime_ += duration;
    }

    // A decaying peak reacts to an expensive frame immediately but releases
    // its extra headroom gradually, avoiding oscillation around the deadline.
    void reportFrameWorkDuration(std::chrono::steady_clock::duration workDuration) {
        const std::chrono::duration<double> sample = workDuration;
        estimatedWorkDuration_ = std::max(sample, estimatedWorkDuration_ * 0.95);
    }

    double fps() const { return fps_; }

    // Test/diagnostic accessor: the next frame deadline. Exposed so tests can
    // verify that drift recovery snapped the schedule to "now" rather than
    // leaving it stale. Does not affect runtime behavior.
    std::chrono::steady_clock::time_point nextFrameTime() const { return nextFrameTime_; }

private:
    static void sleepUntilPrecise(std::chrono::steady_clock::time_point deadline) {
#ifdef _WIN32
        // Default Windows Sleep / sleep_until granularity is ~15.6 ms, which
        // causes severe 60 FPS frame-pacing jitter. A high-resolution waitable
        // timer achieves ~0.5 ms wakeups without changing global timer ticks.
        auto remaining = deadline - std::chrono::steady_clock::now();
        if (remaining <= std::chrono::steady_clock::duration::zero()) return;
        thread_local struct HighResTimer {
            HANDLE handle = CreateWaitableTimerExW(
                nullptr, nullptr,
                CREATE_WAITABLE_TIMER_MANUAL_RESET | CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                TIMER_ALL_ACCESS);
            ~HighResTimer() {
                if (handle != nullptr) CloseHandle(handle);
            }
        } timer;
        if (timer.handle != nullptr) {
            const auto ticks100ns =
                std::chrono::duration_cast<std::chrono::nanoseconds>(remaining).count() / 100;
            if (ticks100ns > 0) {
                LARGE_INTEGER dueTime{};
                dueTime.QuadPart = -ticks100ns;
                if (SetWaitableTimerEx(timer.handle, &dueTime, 0, nullptr, nullptr, nullptr, 0)) {
                    WaitForSingleObject(timer.handle, INFINITE);
                    return;
                }
            }
        }
#endif
        std::this_thread::sleep_until(deadline);
    }

    static constexpr std::chrono::duration<double> safetyMargin_{0.002};
    static constexpr std::chrono::duration<double> maxFrameDelay_{0.006};

    double fps_ = 60.0;
    std::chrono::duration<double> frameDuration_{1.0 / 60.0};
    std::chrono::duration<double> estimatedWorkDuration_{1.0 / 120.0};
    std::chrono::steady_clock::time_point nextFrameTime_;
};

}  // namespace romm
