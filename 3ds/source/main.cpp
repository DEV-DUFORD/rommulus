#include "ui/romm_app.hpp"
#include <3ds.h>
#include <memory>

// 256 KB main stack for libarchive + all 11 statically linked libretro cores.
u32 __stacksize__ = 256 * 1024;

extern "C" {
extern char* fake_heap_start;
extern char* fake_heap_end;
extern u32 __ctru_heap;
extern u32 __ctru_linear_heap;
extern u32 __ctru_heap_size;
extern u32 __ctru_linear_heap_size;

// Dynamic Old 3DS / New 3DS heap split:
//   - New 3DS (~96 MB avail): 24 MB linear (fits 720p Level 3.2/4.x mvdstd workbuf + GPU covers) + ~72 MB regular heap
//   - Old 3DS/2DS (~37 MB avail): 6 MB linear (12 GPU covers + framebuffers + audio) + ~31 MB regular heap
//     so 4-16 MB .7z LZMA2 extractions & GBA/SNES ROMs run cleanly without OOM!
void __system_allocateHeaps(void) {
    u32 tmp = 0;
    Handle reslimit = 0;
    s64 maxMem = 0, curMem = 0;
    ResourceLimitType limType = RESLIMIT_COMMIT;

    if (R_FAILED(svcGetResourceLimit(&reslimit, CUR_PROCESS_HANDLE))) {
        svcBreak(USERBREAK_PANIC);
    }
    svcGetResourceLimitLimitValues(&maxMem, reslimit, &limType, 1);
    svcGetResourceLimitCurrentValues(&curMem, reslimit, &limType, 1);
    svcCloseHandle(reslimit);

    u32 avail = static_cast<u32>(maxMem - curMem) & ~0xFFFu;
    u32 wantLinear = (avail >= 80u * 1024u * 1024u)
        ? (24u * 1024u * 1024u)
        : (6u * 1024u * 1024u);
    if (wantLinear > avail / 2) wantLinear = (avail / 2) & ~0xFFFu;

    __ctru_linear_heap_size = wantLinear;
    __ctru_heap_size = avail - wantLinear;

    if (R_FAILED(svcControlMemory(&__ctru_heap, 0x08000000, 0x0, __ctru_heap_size,
                                  MEMOP_ALLOC, static_cast<MemPerm>(MEMPERM_READ | MEMPERM_WRITE)))) {
        svcBreak(USERBREAK_PANIC);
    }
    if (R_FAILED(svcControlMemory(&__ctru_linear_heap, 0x0, 0x0, __ctru_linear_heap_size,
                                  MEMOP_ALLOC_LINEAR, static_cast<MemPerm>(MEMPERM_READ | MEMPERM_WRITE)))) {
        svcBreak(USERBREAK_PANIC);
    }

    mappableInit(0x10000000, 0x14000000);
    fake_heap_start = reinterpret_cast<char*>(__ctru_heap);
    fake_heap_end = fake_heap_start + __ctru_heap_size;
    (void)tmp;
}
}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    auto app = std::make_unique<romm3ds::RommApp3DS>();
    if (app->init()) {
        app->run();
    }
    return 0;
}
