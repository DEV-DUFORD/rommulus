#include "ui/romm_app_dsi.hpp"

#include <memory>
#include <new>

int main(int argc, char* argv[]) {
    // Heap-allocate RommAppDSi (~2.2 KB) so we keep DSi ARM9's 9.6 KB DTCM stack free!
    std::unique_ptr<rommdsi::RommAppDSi> app(new (std::nothrow) rommdsi::RommAppDSi());
    if (!app) return 1;
    if (app->init(argc, argv)) {
        app->run();
    }
    app->shutdown();
    return 0;
}
