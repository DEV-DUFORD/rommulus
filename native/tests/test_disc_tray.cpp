// test_disc_tray.cpp — changing the disc of a running game: the order of the
// core's disk control calls, how long the tray stays open, and the requests
// that are ignored.
#include "disc_tray.h"

#include "romm_test.h"

#include <string>
#include <vector>

using romm::DiscTray;

namespace {

// A core with discs, which notes the calls that change something.
struct FakeCore {
    unsigned count = 0;
    unsigned index = 0;
    unsigned unreadable = ~0u;
    bool trayOpen = false;
    std::vector<std::string> calls;
};
FakeCore g_core;

bool setEjectState(bool ejected) {
    g_core.calls.push_back(ejected ? "open" : "close");
    g_core.trayOpen = ejected;
    return true;
}
bool getEjectState() { return g_core.trayOpen; }
unsigned getImageIndex() { return g_core.index; }
bool setImageIndex(unsigned index) {
    g_core.calls.push_back("disc " + std::to_string(index));
    if (index == g_core.unreadable) return false;
    g_core.index = index;
    return true;
}
unsigned getNumImages() { return g_core.count; }

struct retro_disk_control_callback fakeInterface() {
    struct retro_disk_control_callback callbacks {};
    callbacks.set_eject_state = setEjectState;
    callbacks.get_eject_state = getEjectState;
    callbacks.get_image_index = getImageIndex;
    callbacks.set_image_index = setImageIndex;
    callbacks.get_num_images = getNumImages;
    return callbacks;
}

void runFrames(DiscTray& tray, int frames) {
    for (int i = 0; i < frames; ++i) tray.beforeFrame();
}

using Calls = std::vector<std::string>;

}  // namespace

int main() {
    const auto callbacks = fakeInterface();

    // The disc of a state goes in at once, with the tray closed after it. The
    // one that is in already is left alone.
    {
        g_core = FakeCore{};
        g_core.count = 2;
        DiscTray tray;
        CHECK(tray.insertForState(0));
        CHECK(!tray.insertForState(1));
        tray.setInterface(&callbacks);
        CHECK(tray.insertForState(0));
        CHECK(!tray.insertForState(2));
        CHECK(g_core.calls.empty());
        CHECK(tray.insertForState(1));
        CHECK((g_core.calls == Calls{"open", "disc 1", "close"}));
        runFrames(tray, DiscTray::kOpenFrames * 2);
        CHECK_EQ(g_core.calls.size(), 3u);
        CHECK_EQ(tray.index(), 1u);

        g_core.calls.clear();
        g_core.unreadable = 0;
        CHECK(!tray.insertForState(0));
        CHECK((g_core.calls == Calls{"open", "disc 0", "disc 1", "close"}));
    }

    // A state that was saved with the tray open gets it closed.
    {
        g_core = FakeCore{};
        g_core.count = 2;
        DiscTray tray;
        tray.setInterface(&callbacks);
        tray.afterStateLoaded();
        runFrames(tray, DiscTray::kOpenFrames * 2);
        CHECK(g_core.calls.empty());
        g_core.trayOpen = true;
        tray.afterStateLoaded();
        runFrames(tray, DiscTray::kOpenFrames);
        CHECK((g_core.calls == Calls{"close"}));
    }

    // A core without discs: nothing to change, and nothing is called.
    {
        DiscTray tray;
        tray.beforeFrame();
        CHECK_EQ(tray.count(), 0u);
        CHECK(!tray.requestDisc(0));
    }

    // The new disc goes in with the tray open, and the tray closes only after
    // the game has run for a while.
    {
        g_core = FakeCore{};
        g_core.count = 2;
        DiscTray tray;
        tray.setInterface(&callbacks);
        CHECK_EQ(tray.count(), 0u);
        tray.beforeFrame();
        CHECK_EQ(tray.count(), 2u);
        CHECK_EQ(tray.index(), 0u);

        CHECK(tray.requestDisc(1));
        CHECK(g_core.calls.empty());
        tray.beforeFrame();
        CHECK((g_core.calls == Calls{"open", "disc 1"}));
        CHECK_EQ(tray.index(), 1u);
        runFrames(tray, DiscTray::kOpenFrames - 1);
        CHECK_EQ(g_core.calls.size(), 2u);
        tray.beforeFrame();
        CHECK((g_core.calls == Calls{"open", "disc 1", "close"}));
        runFrames(tray, DiscTray::kOpenFrames * 2);
        CHECK_EQ(g_core.calls.size(), 3u);
    }

    // The disc that is in already, and one that doesn't exist.
    {
        g_core = FakeCore{};
        g_core.count = 2;
        DiscTray tray;
        tray.setInterface(&callbacks);
        tray.beforeFrame();
        CHECK(!tray.requestDisc(2));
        CHECK(tray.requestDisc(0));
        tray.beforeFrame();
        CHECK(g_core.calls.empty());
    }

    // A second change while the tray is open starts the wait again.
    {
        g_core = FakeCore{};
        g_core.count = 3;
        DiscTray tray;
        tray.setInterface(&callbacks);
        tray.beforeFrame();
        tray.requestDisc(1);
        runFrames(tray, DiscTray::kOpenFrames / 2);
        tray.requestDisc(2);
        runFrames(tray, DiscTray::kOpenFrames);
        CHECK((g_core.calls == Calls{"open", "disc 1", "open", "disc 2"}));
        tray.beforeFrame();
        CHECK_EQ(g_core.calls.back(), std::string("close"));
        CHECK_EQ(tray.index(), 2u);
    }

    // The old disc goes back in when the new one can't be read.
    {
        g_core = FakeCore{};
        g_core.count = 2;
        g_core.unreadable = 1;
        DiscTray tray;
        tray.setInterface(&callbacks);
        tray.beforeFrame();
        tray.requestDisc(1);
        runFrames(tray, DiscTray::kOpenFrames + 1);
        CHECK((g_core.calls == Calls{"open", "disc 1", "disc 0", "close"}));
        CHECK_EQ(tray.index(), 0u);
    }

    // A request the last game didn't get to isn't carried out in the next.
    {
        g_core = FakeCore{};
        g_core.count = 2;
        DiscTray tray;
        tray.setInterface(&callbacks);
        tray.beforeFrame();
        CHECK(tray.requestDisc(1));
        tray.setInterface(&callbacks);
        runFrames(tray, 2);
        CHECK(g_core.calls.empty());
    }

    // A core that takes its interface back has no discs left.
    {
        g_core = FakeCore{};
        g_core.count = 2;
        DiscTray tray;
        tray.setInterface(&callbacks);
        tray.beforeFrame();
        tray.setInterface(nullptr);
        CHECK_EQ(tray.count(), 0u);
        CHECK(!tray.requestDisc(1));
        tray.beforeFrame();
        CHECK(g_core.calls.empty());
    }

    return rommtest::finish("test_disc_tray");
}
