/* Cartridge platform used by the CPU bring-up runner. */
#ifndef R43_N64_H
#define R43_N64_H
#include "r43.h"

typedef struct n64 n64;
struct n64 {
    r43 cpu;
    const uint8_t *rom;
    size_t rom_size;
    uint8_t pif[64], sp_mem[8192];
    uint32_t sp[8], sp_pc, dp[8], mi[4], vi[14], ai[6], pi[13], si[7];
    uint32_t vector; /* source of the installed exception trampoline */
    uint64_t vi_deadline, vi_period, pi_end, si_end, ai_end;
    uint32_t ai_pending, ai_bytes, ai_phase;
    uint32_t fields, irq, pi_count, si_count, sp_count, vi_updates, joypad;
    uint64_t pi_bytes;
    void (*dma)(n64 *, uint32_t, uint32_t, uint32_t);
    /* Set before running to enable clocked NTSC AI. The borrowed span is
     * big-endian signed stereo, valid only during the callback. With no sink
     * retain the coarse single-timer model for legacy bring-up traces. */
    void (*audio)(n64 *, const uint8_t *pcm, uint32_t bytes, uint32_t hz);
    int (*task)(n64 *);
};

int n64_start(n64 *, uint8_t *, size_t, const uint8_t *, size_t, uint32_t entry);
void n64_events(r43 *);
#endif
