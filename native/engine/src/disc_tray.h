// disc_tray.h — changes the disc of a running game through the disk control
// interface its core registered (RETRO_ENVIRONMENT_SET_DISK_CONTROL_*).
//
// A core learns its discs from the playlist it was started with. To change
// one, the frontend opens the tray, picks the image and closes the tray again.
// The tray stays open while the game runs for a moment: a game waiting for its
// next disc looks for the lid opening, and could miss it if all three steps
// happened between two frames.
#pragma once

#include "libretro.h"

#include <atomic>

namespace romm {

class DiscTray {
public:
    // How many frames the game runs with the tray open, about a second.
    static constexpr int kOpenFrames = 60;

    // Takes the core's callbacks, or none (nullptr) when it has no discs.
    // Emulation thread, or before it starts.
    void setInterface(const struct retro_disk_control_callback* callbacks) {
        callbacks_ = callbacks != nullptr ? *callbacks : retro_disk_control_callback{};
        framesUntilClosed_ = 0;
        requested_.store(-1);
        count_.store(0);
        index_.store(0);
    }

    // The discs of the running game and the one that is in, as of the last
    // frame. Any thread.
    unsigned count() const { return count_.load(); }
    unsigned index() const { return index_.load(); }

    // Asks for the disc at index (from 0). It is changed before the next
    // frame, so a paused game gets it when it resumes. Any thread.
    bool requestDisc(unsigned index) {
        if (index >= count()) return false;
        requested_.store(static_cast<int>(index));
        return true;
    }

    // Call before every retro_run(). Emulation thread only.
    void beforeFrame() {
        if (callbacks_.get_num_images == nullptr || callbacks_.get_image_index == nullptr ||
            callbacks_.set_image_index == nullptr || callbacks_.set_eject_state == nullptr) {
            return;
        }
        if (framesUntilClosed_ > 0 && --framesUntilClosed_ == 0) {
            callbacks_.set_eject_state(false);
        }
        const int requested = requested_.exchange(-1);
        if (requested >= 0) change(static_cast<unsigned>(requested));

        count_.store(callbacks_.get_num_images());
        index_.store(callbacks_.get_image_index());
    }

private:
    void change(unsigned requested) {
        const unsigned previous = callbacks_.get_image_index();
        if (requested == previous || !callbacks_.set_eject_state(true)) return;
        // A disc that can't be read must not leave the game with none.
        if (!callbacks_.set_image_index(requested)) callbacks_.set_image_index(previous);
        framesUntilClosed_ = kOpenFrames;
    }

    struct retro_disk_control_callback callbacks_ {};
    int framesUntilClosed_ = 0;
    std::atomic<int> requested_{-1};
    std::atomic<unsigned> count_{0};
    std::atomic<unsigned> index_{0};
};

}  // namespace romm
