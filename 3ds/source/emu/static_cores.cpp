#include "static_cores.hpp"
#include <cerrno>
#include <cstring>
#include <malloc.h>

// Luma3DS grants svcControlProcessMemory (112) + Rosalina svcCustomBackdoor (0x80) for gpSP's ARM11 JIT!
extern "C" int __ctr_svchax = 1;

// Newlib on 3DS provides memalign() rather than POSIX posix_memalign();
// provide a minimal wrapper for cores (e.g. Genesis Plus GX) that call it.
extern "C" int posix_memalign(void** memptr, size_t alignment, size_t size) {
    if (!memptr || alignment == 0 || (alignment & (alignment - 1)) != 0) return EINVAL;
    void* p = memalign(alignment, size);
    if (!p) return ENOMEM;
    *memptr = p;
    return 0;
}

#define DECLARE_STATIC_CORE(prefix) \
extern "C" { \
    void prefix##_retro_init(void); \
    void prefix##_retro_deinit(void); \
    unsigned prefix##_retro_api_version(void); \
    void prefix##_retro_get_system_info(struct retro_system_info*); \
    void prefix##_retro_get_system_av_info(struct retro_system_av_info*); \
    void prefix##_retro_set_environment(retro_environment_t); \
    void prefix##_retro_set_video_refresh(retro_video_refresh_t); \
    void prefix##_retro_set_audio_sample(retro_audio_sample_t); \
    void prefix##_retro_set_audio_sample_batch(retro_audio_sample_batch_t); \
    void prefix##_retro_set_input_poll(retro_input_poll_t); \
    void prefix##_retro_set_input_state(retro_input_state_t); \
    void prefix##_retro_set_controller_port_device(unsigned, unsigned); \
    void prefix##_retro_reset(void); \
    void prefix##_retro_run(void); \
    size_t prefix##_retro_serialize_size(void); \
    bool prefix##_retro_serialize(void*, size_t); \
    bool prefix##_retro_unserialize(const void*, size_t); \
    void prefix##_retro_cheat_reset(void); \
    void prefix##_retro_cheat_set(unsigned, bool, const char*); \
    bool prefix##_retro_load_game(const struct retro_game_info*); \
    bool prefix##_retro_load_game_special(unsigned, const struct retro_game_info*, size_t); \
    void prefix##_retro_unload_game(void); \
    unsigned prefix##_retro_get_region(void); \
    void* prefix##_retro_get_memory_data(unsigned); \
    size_t prefix##_retro_get_memory_size(unsigned); \
}

#define MAKE_VTABLE(id_str, prefix) { \
    id_str, \
    prefix##_retro_init, \
    prefix##_retro_deinit, \
    prefix##_retro_api_version, \
    prefix##_retro_get_system_info, \
    prefix##_retro_get_system_av_info, \
    prefix##_retro_set_environment, \
    prefix##_retro_set_video_refresh, \
    prefix##_retro_set_audio_sample, \
    prefix##_retro_set_audio_sample_batch, \
    prefix##_retro_set_input_poll, \
    prefix##_retro_set_input_state, \
    prefix##_retro_set_controller_port_device, \
    prefix##_retro_reset, \
    prefix##_retro_run, \
    prefix##_retro_serialize_size, \
    prefix##_retro_serialize, \
    prefix##_retro_unserialize, \
    prefix##_retro_cheat_reset, \
    prefix##_retro_cheat_set, \
    prefix##_retro_load_game, \
    prefix##_retro_load_game_special, \
    prefix##_retro_unload_game, \
    prefix##_retro_get_region, \
    prefix##_retro_get_memory_data, \
    prefix##_retro_get_memory_size \
}

DECLARE_STATIC_CORE(gambatte)
DECLARE_STATIC_CORE(fceumm)
DECLARE_STATIC_CORE(mgba)
DECLARE_STATIC_CORE(gpsp)
DECLARE_STATIC_CORE(snes9x)
DECLARE_STATIC_CORE(snes9x2002)
DECLARE_STATIC_CORE(genesis_plus_gx)
DECLARE_STATIC_CORE(beetle_pce_fast)
DECLARE_STATIC_CORE(stella)
DECLARE_STATIC_CORE(prosystem)
DECLARE_STATIC_CORE(handy)
DECLARE_STATIC_CORE(mednafen_ngp)
DECLARE_STATIC_CORE(mednafen_wswan)

namespace romm3ds {

const CoreApiVTable* findStaticCore(const std::string& coreId) {
    static const CoreApiVTable kTable[] = {
        MAKE_VTABLE("gambatte", gambatte),
        MAKE_VTABLE("fceumm", fceumm),
        MAKE_VTABLE("mgba", mgba),
        MAKE_VTABLE("gpsp", gpsp),
        MAKE_VTABLE("snes9x", snes9x),
        MAKE_VTABLE("snes9x2002", snes9x2002),
        MAKE_VTABLE("genesis_plus_gx", genesis_plus_gx),
        MAKE_VTABLE("beetle_pce_fast", beetle_pce_fast),
        MAKE_VTABLE("stella", stella),
        MAKE_VTABLE("prosystem", prosystem),
        MAKE_VTABLE("handy", handy),
        MAKE_VTABLE("mednafen_ngp", mednafen_ngp),
        MAKE_VTABLE("mednafen_wswan", mednafen_wswan),
    };
    for (const auto& entry : kTable) {
        if (coreId == entry.coreId) return &entry;
    }
    return nullptr;
}

} // namespace romm3ds
