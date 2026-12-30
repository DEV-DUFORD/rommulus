// test_frame_tasks.cpp — tasks run on the emulation thread, hand back their
// result, and never leave the thread that asked for them waiting.
#include "frame_tasks.h"

#include "romm_test.h"

#include <atomic>
#include <chrono>
#include <thread>

using romm::FrameTasks;

int main() {
    // Nothing to run them: refused at once.
    {
        FrameTasks tasks;
        bool ran = false;
        CHECK(!tasks.run([&] { return ran = true; }));
        CHECK(!ran);
    }

    // They run on the thread that calls runWaiting(), and the caller gets what
    // they return.
    {
        FrameTasks tasks;
        tasks.open();
        std::atomic<bool> stop{false};
        std::thread emulation([&] {
            while (!stop.load()) {
                tasks.runWaiting();
                std::this_thread::yield();
            }
        });
        std::thread::id ranOn;
        CHECK(tasks.run([&] {
            ranOn = std::this_thread::get_id();
            return true;
        }));
        CHECK(ranOn == emulation.get_id());
        CHECK(!tasks.run([] { return false; }));
        stop.store(true);
        emulation.join();
    }

    // A task that is waiting when the thread ends, or can't run it, is refused.
    for (const bool closes : {true, false}) {
        FrameTasks tasks;
        tasks.open();
        std::atomic<bool> answered{false};
        std::atomic<bool> ran{false};
        bool result = true;
        std::thread caller([&] {
            result = tasks.run([&] {
                ran.store(true);
                return true;
            });
            answered.store(true);
        });
        while (!answered.load()) {
            if (closes) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                tasks.close();
            } else {
                tasks.refuseWaiting();
            }
            std::this_thread::yield();
        }
        caller.join();
        CHECK(!result);
        CHECK(!ran.load());
    }

    return rommtest::finish("test_frame_tasks");
}
