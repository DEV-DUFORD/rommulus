// frame_tasks.h — work that other threads want done on the emulation thread.
//
// Some cores can only save and load a state on the thread they run on:
// Mupen64Plus-Next switches between the stacks of its coroutines for it, and
// draws while it does. The emulation thread runs the tasks between two frames,
// also while the game is paused.
#pragma once

#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <utility>

namespace romm {

class FrameTasks {
public:
    // Has the task run on the emulation thread and waits for its result. False
    // when there is no such thread, or it can't run the task now. Any thread
    // but the emulation thread.
    bool run(std::function<bool()> task) {
        std::future<bool> result;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!open_) return false;
            waiting_.push_back(Task{std::move(task), {}});
            result = waiting_.back().result.get_future();
        }
        return result.get();
    }

    // Tasks are taken from open() until close().
    void open() {
        std::lock_guard<std::mutex> lock(mutex_);
        open_ = true;
    }
    void close() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            open_ = false;
        }
        refuseWaiting();
    }

    // Emulation thread only.
    void runWaiting() {
        for (Task& task : takeWaiting()) task.result.set_value(task.work());
    }
    void refuseWaiting() {
        for (Task& task : takeWaiting()) task.result.set_value(false);
    }

private:
    struct Task {
        std::function<bool()> work;
        std::promise<bool> result;
    };

    std::deque<Task> takeWaiting() {
        std::lock_guard<std::mutex> lock(mutex_);
        return std::exchange(waiting_, {});
    }

    std::mutex mutex_;
    bool open_ = false;
    std::deque<Task> waiting_;
};

}  // namespace romm
