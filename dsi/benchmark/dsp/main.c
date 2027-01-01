#include <fat.h>
#include <filesystem.h>
#include <nds.h>
#include <nds/arm9/cp15.h>
#include <nds/system_counter.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "kiss_fft.h"
#include "opus.h"
#include "protocol.h"
#include "../replay.h"
#include "../../source/stream/video.h"

#define RESULTS "sd:/RomMulusDSP.csv"
enum { HZ = BUS_CLOCK / 64, RATE = 24000, SAMPLES = RATE / 100, PACKETS = 1000,
       PACKET_BYTES = 60, PREBUFFER = 10, FPS = 30 };
_Static_assert(FRAME_COUNT * 100 == PACKETS * FPS, "Clip durations differ");

static uint8_t packets[PACKETS][PACKET_BYTES];
static int16_t pcm[PACKETS][SAMPLES] __attribute__((aligned(32)));
static int16_t reference[PACKETS][SAMPLES];
static uint16_t dsp_address;
static uint16_t words[BUFFER_WORDS];
static uint32_t packet_ticks[PACKETS];
static char diagnostic[128];
static bool offload, mixed;
static const char *fft_error;
static unsigned fft_calls, fft_ticks, wait_ticks;

void log_printf(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(diagnostic, sizeof(diagnostic), fmt, args);
    va_end(args);
}

static uint32_t ticks(void) {
    return (uint32_t)systemCounterGetTicks();
}

static bool send_command(uint16_t command) {
    uint32_t start = ticks();
    while (!dspSendDataReady(0)) {
        if (ticks() - start > HZ / 2) {
            fft_error = "DSP CMD0 timeout";
            return false;
        }
        if (mixed) cothread_yield();
    }
    wait_ticks += ticks() - start;
    dspSendData(0, command);
    return true;
}

static bool receive_reply(uint16_t *value) {
    uint32_t start = ticks();
    while (!dspReceiveDataReady(0)) {
        if (ticks() - start > HZ / 2) {
            fft_error = dspSendDataReady(0) ? "DSP reply timeout" : "DSP command unread";
            return false;
        }
        if (mixed) cothread_yield();
    }
    wait_ticks += ticks() - start;
    *value = dspReceiveData(0);
    return true;
}

static bool reply(unsigned expected) {
    uint16_t result;
    if (!receive_reply(&result)) return false;
    if (result == expected) return true;
    fft_error = "Bad DSP reply";
    return false;
}

// End each burst at the hardware FIFO depth. Free-running reads can prefetch
// past the buffer, and the last writes must drain before the DSP starts.
static bool transfer_words(unsigned count, bool read) {
    enum { BURST = 16 };
    if (!count || count > BUFFER_WORDS || count % BURST) {
        fft_error = "Invalid FIFO length";
        return false;
    }
    uint32_t start = ticks();
    dspSpinWait();
    uint16_t saved = REG_DSP_PCFG;
    uint16_t config = saved & ~(DSP_PCFG_MEMSEL_MASK | DSP_PCFG_RLEN_MASK | DSP_PCFG_RSTART);
    config |= DSP_PCFG_MEMSEL_DATA | DSP_PCFG_AUTOINC;
    for (unsigned base = 0; base < count; base += BURST) {
        dspSpinWait();
        if (!read) REG_DSP_PCFG = config;
        REG_DSP_PADR = dsp_address + base;
        if (read) {
            dspSpinWait();
            REG_DSP_PCFG = config | DSP_PCFG_RSTART | DSP_PCFG_RLEN_16;
        }
        for (unsigned i = base; i < base + BURST; ++i) {
            dspSpinWait();
            while (read ? !(REG_DSP_PSTS & DSP_PSTS_RD_FIFO_READY) : (REG_DSP_PSTS & DSP_PSTS_WR_FIFO_FULL)) {
                if (ticks() - start > HZ / 2) {
                    fft_error = read ? "FIFO read timeout" : "FIFO write timeout";
                    break;
                }
            }
            if (fft_error) break;
            if (read) words[i] = REG_DSP_PDATA;
            else REG_DSP_PDATA = words[i];
        }
        dspSpinWait();
        while (!read && !fft_error && !(REG_DSP_PSTS & DSP_PSTS_WR_FIFO_EMPTY)) {
            if (ticks() - start > HZ / 2) {
                fft_error = "FIFO drain timeout";
                break;
            }
        }
        REG_DSP_PCFG = saved;
        if (fft_error) return false;
    }
    return true;
}

static void dsp_fft(kiss_fft_cpx *data, unsigned n) {
    if (n != 60 && n != 240) {
        fft_error = "Unexpected Opus FFT size";
        return;
    }
    // Teak stores the high half of a 32-bit accumulator first.
    for (unsigned i = 0; i < n; ++i) {
        words[4*i] = (uint32_t)data[i].r >> 16;
        words[4*i+1] = data[i].r;
        words[4*i+2] = (uint32_t)data[i].i >> 16;
        words[4*i+3] = data[i].i;
    }
    if (!transfer_words(n * 4, false) || !send_command(n) || !reply(n) ||
        !transfer_words(n * 4, true)) return;
    for (unsigned i = 0; i < n; ++i) {
        data[i].r = ((uint32_t)words[4*i] << 16) | words[4*i+1];
        data[i].i = ((uint32_t)words[4*i+2] << 16) | words[4*i+3];
    }
}

void __real_opus_fft_impl(const kiss_fft_state *st, kiss_fft_cpx *data);

void __wrap_opus_fft_impl(const kiss_fft_state *st, kiss_fft_cpx *data) {
    if (fft_error) return;
    uint32_t start = ticks();
    if (offload) dsp_fft(data, st->nfft);
    else __real_opus_fft_impl(st, data);
    fft_ticks += ticks() - start;
    ++fft_calls;
}

static bool decode(OpusDecoder *decoder, unsigned i) {
    int n = opus_decode(decoder, packets[i], PACKET_BYTES, pcm[i], SAMPLES, 0);
    if (fft_error || n != SAMPLES) {
        log_printf("%s at packet %u (FFT %u)", fft_error ? fft_error : "Opus decode failed", i, fft_calls);
        return false;
    }
    return true;
}

static int compare_ticks(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

typedef struct {
    const char *mode;
    OpusDecoder *decoder;
    uint32_t start, audio_us, p95_us, fft_us, wait_us, mixed_us;
    unsigned slow, calls, late_audio, late_video;
    bool audio_ok;
} Run;

static bool audio_only(Run *run, bool first) {
    fft_calls = fft_ticks = wait_ticks = 0;
    if (opus_decoder_init(run->decoder, RATE, 1) != OPUS_OK) {
        log_printf("Opus init failed");
        return false;
    }
    uint32_t start = ticks();
    for (unsigned i = 0; i < PACKETS; ++i) {
        uint32_t before = ticks();
        if (!decode(run->decoder, i)) return false;
        packet_ticks[i] = ticks() - before;
        if (packet_ticks[i] > HZ / 100) ++run->slow;
    }
    run->audio_us = systemCounterTicksToUsec(ticks() - start);
    run->calls = fft_calls;
    run->fft_us = systemCounterTicksToUsec(fft_ticks);
    run->wait_us = systemCounterTicksToUsec(wait_ticks);
    qsort(packet_ticks, PACKETS, sizeof(packet_ticks[0]), compare_ticks);
    run->p95_us = systemCounterTicksToUsec(packet_ticks[PACKETS * 95 / 100 - 1]);
    if (run->calls < PACKETS || !run->audio_us) {
        log_printf("Missing Opus transforms");
        return false;
    }
    if (first) memcpy(reference, pcm, sizeof(pcm));
    else if (memcmp(reference, pcm, sizeof(pcm))) {
        log_printf("Opus PCM mismatch");
        return false;
    }
    return true;
}

static void wait_until(uint32_t start, uint32_t offset) {
    while (ticks() - start < offset) cothread_yield_irq(IRQ_ALL);
}

static int audio_worker(void *arg) {
    Run *run = arg;
    for (unsigned i = PREBUFFER; i < PACKETS; ++i) {
        wait_until(run->start, (i - PREBUFFER) * HZ / 100);
        if (!decode(run->decoder, i)) return 1;
        DC_FlushRange(pcm[i], sizeof(pcm[i]));
        if (ticks() - run->start >= i * HZ / 100) ++run->late_audio;
    }
    run->audio_ok = true;
    return 0;
}

static bool combined(Run *run) {
    if (opus_decoder_init(run->decoder, RATE, 1) != OPUS_OK) {
        log_printf("Opus restart failed");
        return false;
    }
    fft_calls = 0;
    memset(pcm, 0, sizeof(pcm));
    for (unsigned i = 0; i < PREBUFFER; ++i)
        if (!decode(run->decoder, i)) return false;
    DC_FlushRange(pcm, sizeof(pcm));
    VdecPicture pic;
    swiWaitForVBlank();
    run->start = ticks();
    int channel = soundPlaySample(pcm, SoundFormat_16Bit, sizeof(pcm), RATE, 70, 64, false, 0);
    if (channel < 0) {
        log_printf("Sound channel unavailable");
        return false;
    }
    cothread_t worker = cothread_create(audio_worker, run, 64 * 1024, 0);
    if (worker < 0) {
        soundKill(channel);
        log_printf("Audio thread failed");
        return false;
    }
    bool ok = true;
    for (unsigned i = 0; i < FRAME_COUNT; ++i) {
        wait_until(run->start, i * HZ / FPS);
        if (!replay_next(&pic)) {
            ok = false;
            break;
        }
        render_picture(&pic);
        present_picture();
        if (ticks() - run->start > (i + 1) * HZ / FPS) ++run->late_video;
    }
    wait_for_flip();
    while (!cothread_has_joined(worker)) cothread_yield_irq(IRQ_ALL);
    run->mixed_us = systemCounterTicksToUsec(ticks() - run->start);
    cothread_delete(worker);
    wait_until(run->start, 10 * HZ);
    soundKill(channel);
    if (!ok || !run->audio_ok || !replay_verify(&pic)) return false;
    if (fft_calls != run->calls || memcmp(reference, pcm, sizeof(pcm))) {
        log_printf("Mixed PCM mismatch");
        return false;
    }
    return true;
}

static bool save(const Run *run, const char *status) {
    FILE *file = fopen(RESULTS, "a");
    if (!file) return false;
    bool ok = fseek(file, 0, SEEK_END) == 0;
    long size = ftell(file);
    if (size == 0)
        ok = ok && fprintf(file, "mode,status,nwram_kib,audio_1000_us,packet_p95_us,over_10ms,fft_calls,"
                           "fft_total_us,dsp_wait_us,mixed_us,audio_late,video_late\n") > 0;
    ok = ok && size >= 0 && fprintf(file, "%s,\"%s\",%u,%lu,%lu,%u,%u,%lu,%lu,%lu,%u,%u\n",
        run->mode, status, fastmem_enabled() ? (unsigned)(fastmem_size() / 1024) : 0,
        (unsigned long)run->audio_us, (unsigned long)run->p95_us,
        run->slow, run->calls, (unsigned long)run->fft_us, (unsigned long)run->wait_us,
        (unsigned long)run->mixed_us, run->late_audio, run->late_video) > 0;
    return fclose(file) == 0 && ok;
}

static bool read_asset(const char *path, void *dst, size_t capacity, bool exact) {
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    size_t len = fread(dst, 1, capacity, file);
    bool ok = len && (!exact || len == capacity) && fgetc(file) == EOF && !ferror(file);
    return fclose(file) == 0 && ok;
}

static bool start_dsp(void) {
    static uint32_t firmware[16384];
    if (!read_asset("nitro:/teak.tlf", firmware, sizeof(firmware), false)) {
        log_printf("Cannot load teak.tlf");
        return false;
    }
    int rc = dspExecuteDefaultTLF(firmware);
    if (rc != DSP_EXEC_OK) {
        log_printf("DSP boot error %d", rc);
        return false;
    }
    if (!reply(DSP_HELLO)) {
        log_printf("Boot: %s", fft_error);
        return false;
    }
    if (!send_command(GET_BUFFER) || !receive_reply(&dsp_address)) {
        log_printf("Buffer: %s", fft_error);
        return false;
    }
    if (dsp_address < 0x500 || dsp_address + BUFFER_WORDS > 0x8000) {
        log_printf("Invalid DSP address %04x", dsp_address);
        return false;
    }
    // Test arithmetic without the FIFO, then both FIFO directions without
    // arithmetic. Report all four first failures in one hardware run.
    uint16_t short_bad, long_bad, write_bad;
    if (!send_command(LOCAL_FFT | 60) || !receive_reply(&short_bad) ||
        !send_command(LOCAL_FFT | 240) || !receive_reply(&long_bad)) {
        log_printf("Local FFT: %s", fft_error);
        return false;
    }
    for (unsigned i = 0; i < BUFFER_WORDS; ++i) words[i] = PATTERN_IN ^ i;
    if (!transfer_words(BUFFER_WORDS, false) || !send_command(CHECK_WORDS) ||
        !receive_reply(&write_bad) || !transfer_words(BUFFER_WORDS, true)) {
        log_printf("Pattern: %s (FFT60 %d FFT240 %d)", fft_error, short_bad - 1, long_bad - 1);
        return false;
    }
    int read_bad = -1;
    for (unsigned i = 0; i < BUFFER_WORDS; ++i) {
        if (words[i] != (PATTERN_OUT ^ i)) {
            read_bad = i;
            break;
        }
    }
    if (short_bad || long_bad || write_bad || read_bad >= 0) {
        log_printf("FFT60 %d FFT240 %d TX %d RX %d", short_bad - 1, long_bad - 1, write_bad - 1, read_bad);
        return false;
    }
    const unsigned sizes[] = {60, 60, 240, 240, 60};
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        kiss_fft_cpx test[240] = {{IMPULSE_REAL, IMPULSE_IMAG}};
        dsp_fft(test, sizes[i]);
        if (fft_error) {
            log_printf("Probe %u (%u): %s", i, sizes[i], fft_error);
            return false;
        }
        for (unsigned j = 0; j < sizes[i]; ++j) {
            if (test[j].r != IMPULSE_REAL || test[j].i != IMPULSE_IMAG) {
                log_printf("Probe %u (%u): bin %u got %08lx/%08lx", i, sizes[i], j,
                           (unsigned long)test[j].r, (unsigned long)test[j].i);
                return false;
            }
        }
    }
    return true;
}

static bool measure(Run *run, bool fast) {
    if (offload && !start_dsp()) return false;
    if (!replay_open("nitro:/192x144.bin", 192, 144)) return false;
    int bytes = opus_decoder_get_size(1);
    run->decoder = fast ? fastmem_alloc(bytes, 32) : malloc(bytes);
    if (!run->decoder) {
        replay_close();
        log_printf("No memory for Opus");
        return false;
    }
    bool ok = audio_only(run, fast);
    if (ok) {
        printf("  Opus %lu us, p95 %lu\n", (unsigned long)run->audio_us / PACKETS,
               (unsigned long)run->p95_us);
        printf("  FFT %lu us, wait %lu\n", (unsigned long)run->fft_us / PACKETS,
               (unsigned long)run->wait_us / PACKETS);
        mixed = true;
        cothread_setup_time_slicing_system_counter(1000);
        ok = combined(run);
        cothread_setup_time_slicing_system_counter(0);
        mixed = false;
    }
    if (!fast) free(run->decoder);
    replay_close();
    return ok;
}

static int benchmark(void *arg) {
    (void)arg;
    if (!fatInitDefault() || !nitroFSInit(NULL) ||
        !read_asset("nitro:/audio.bin", packets, sizeof(packets), true)) {
        puts("SD or NitroFS load failed.");
        return 1;
    }
    uint32_t cache = CP15_GetDataCachable(), buffer = CP15_GetDataBufferable();
    if (!fastmem_init()) {
        puts("DSi NWRAM unavailable.");
        return 1;
    }
    setup_video(192, 144);
    soundEnable();
    const char *modes[] = {"ARM9 NWRAM", "ARM9 RAM", "Teak FFT FIFO16 + ARM9 RAM"};
    for (unsigned i = 0; i < 3; ++i) {
        if (i == 1) {
            // The standard DSP loader takes both B and C. Release all CPU
            // allocations and restore the MPU flags changed by fastmem_init.
            fastmem_set_enabled(false);
            DC_FlushAll();
            __asm__ volatile("mcr p15, 0, %0, c2, c0, 0" :: "r"(cache) : "memory");
            __asm__ volatile("mcr p15, 0, %0, c3, c0, 0" :: "r"(buffer) : "memory");
        }
        Run run = {.mode = modes[i]};
        offload = i == 2;
        printf("%u/3 %s\n", i + 1, run.mode);
        bool ok = measure(&run, i == 0);
        if (offload) dspPowerOff();
        if (!save(&run, ok ? "verified" : diagnostic)) {
            puts("CSV write failed.");
            return 1;
        }
        if (!ok) {
            printf("FAILED: %s\n", diagnostic);
            return 1;
        }
        printf("  Late: A %u/1000 V %u/300\n", run.late_audio, run.late_video);
    }
    puts("\nVerified PCM + video.\n" RESULTS);
    return 0;
}

int main(void) {
    defaultExceptionHandler();
    consoleDemoInit();
    puts("RomMulus | DSi DSP Bench\n24 kHz mono + 192x144 @ 30 FPS\nKeep lid open. Do not power off.");
    if (isDSiMode()) setCpuClock(true);
    if (!isDSiMode() || !(REG_SCFG_CLK & SCFG_CLK_ARM9_TWL)) {
        puts("Boot in fast DSi mode.");
    } else {
        cothread_t job = cothread_create(benchmark, NULL, 96 * 1024, 0);
        if (job < 0) puts("Cannot start benchmark.");
        else {
            while (!cothread_has_joined(job)) cothread_yield_irq(IRQ_VBLANK);
            cothread_delete(job);
        }
    }
    puts("\nSafe to power off.");
    for (;;) swiWaitForVBlank();
}
