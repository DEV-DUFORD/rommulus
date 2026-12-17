// test_frame_scheduler.cpp — fixed-rate pacing, drift recovery, and the
// work-duration headroom clamp. Timing checks are deliberately tolerant:
// sleep_until overshoots under host load but never undershoots.
#include "frame_scheduler.h"

#include "romm_test.h"

#include <chrono>
#include <thread>
#ifdef __APPLE__
#include <pthread/qos.h>
#endif

using namespace std::chrono;
using romm::FrameScheduler;

namespace {

double elapsedMs(steady_clock::time_point start) {
    return duration<double>(steady_clock::now() - start).count() * 1000.0;
}

void testFpsAccessors() {
    FrameScheduler sched(60.0);
    CHECK_EQ(sched.fps(), 60.0);
    sched.setFps(30.0);
    CHECK_EQ(sched.fps(), 30.0);
}

void testFixedRatePacing() {
    // 30 frames at 60fps take ~489ms of wall time: the first call sleeps only
    // the 6ms frame-delay budget, the remaining 29 sleep the full 16.67ms
    // frame step.
    FrameScheduler sched(60.0);
    auto start = steady_clock::now();
    for (int i = 0; i < 30; ++i) sched.waitForNextFrame();
    const double ms = elapsedMs(start);
    // One-sided tolerance: sleep_until overshoots under host load but never
    // undershoots, so the lower bound is exact. The upper bound absorbs
    // sustained per-call overshoot (the behind-reset re-anchors the schedule,
    // capping cumulative drift) while still catching a no-op scheduler
    // (~0ms) or a half-rate one (~245ms).
    CHECK(ms >= 400.0);
#ifdef __APPLE__
    // Virtualized macOS CI runners (Apple Virtualization Framework) can add
    // ~15-25ms of wakeup slack per sleep_until across 30 consecutive sleeps.
    CHECK(ms <= 2000.0);
#else
    CHECK(ms <= 800.0);
#endif
}

void testDriftRecovery() {
    // Falling more than one frame behind must reset the schedule instead of
    // bursting frames to catch up: the deadline snaps to "now" and the next
    // call delays by exactly one frame's pacing budget.
    FrameScheduler sched(60.0);
    sched.waitForNextFrame();
    std::this_thread::sleep_for(milliseconds(100));  // ~6 frames behind

    // The deadline must be stale (well in the past) before recovery.
    CHECK(steady_clock::now() - sched.nextFrameTime() > milliseconds(50));

    auto start = steady_clock::now();
    sched.waitForNextFrame();
    const double ms = elapsedMs(start);

    // No catch-up burst: the call must not sleep for the accumulated deficit.
#ifdef __APPLE__
    CHECK(ms < 100.0);
#else
    CHECK(ms < 50.0);
#endif
    // ...but it must sleep for the full 6ms frame-delay budget. That only
    // happens if the reset snapped the stale deadline to "now"; without the
    // reset the deadline is in the past and the call returns in ~0ms.
    // (sleep_until never wakes early, so this bound is CI-safe.)
    CHECK(ms >= 5.0);

    // The reset deadline must have snapped to ~start and advanced by one frame
    // step (16.67ms), not remained stale in the past. Comparing against start
    // (instead of post-sleep now) is immune to VM wakeup overshoot.
    const auto resetAdvance = sched.nextFrameTime() - start;
    CHECK(resetAdvance >= milliseconds(15));
    CHECK(resetAdvance <= milliseconds(30));
}

void testBoundedCatchUp() {
    FrameScheduler sched(60.0);
    sched.waitForNextFrame();
    std::this_thread::sleep_for(milliseconds(350));

    sched.waitForNextFrame(false, milliseconds(200));

    const auto debt = steady_clock::now() - sched.nextFrameTime();
    CHECK(debt > milliseconds(150));
    CHECK(debt <= milliseconds(250));
}

void testExpensiveFrameClampsDelayToZero() {
    // Once the measured frame work exceeds the frame budget minus the safety
    // margin, the scheduler stops delaying (frameDelay clamps to zero).
    FrameScheduler sched(60.0);
    sched.reportFrameWorkDuration(milliseconds(50));
    sched.waitForNextFrame();  // establish a deadline
    auto start = steady_clock::now();
    sched.waitForNextFrame();
    const double ms = elapsedMs(start);
#ifdef __APPLE__
    CHECK(ms < 80.0);
#else
    CHECK(ms < 30.0);
#endif
}

}  // namespace

int main() {
#ifdef __APPLE__
    // Opt out of macOS background LaunchAgent timer coalescing (e.g. headless
    // CI VMs) so sleep_until wakes with real interactive timing precision.
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    testFpsAccessors();
    testFixedRatePacing();
    testDriftRecovery();
    testBoundedCatchUp();
    testExpensiveFrameClampsDelayToZero();
    return rommtest::finish("test_frame_scheduler");
}
