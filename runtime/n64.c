/* Functional MMIO at the cartridge entry point. Timing is deliberately coarse.
 * Unhandled transfers and unknown devices stop the CPU with the faulting address. */
#include "n64.h"
#include <string.h>

enum { SP=1, SI=2, AI=4, VI=8, PI=16, DP=32 };
enum { SPREG=0x04040000, DPREG=0x04100000, MIREG=0x04300000, VIREG=0x04400000,
       AIREG=0x04500000, PIREG=0x04600000, SIREG=0x04800000, CART=0x10000000,
       PIF=0x1fc007c0 };

static uint64_t read_be(const uint8_t *p, unsigned w) {
    uint64_t result = 0;
    for (unsigned i = 0; i < w; ++i) result = (result << 8) | p[i];
    return result;
}

static void put_be(uint8_t *p, unsigned w, uint64_t v) {
    for (unsigned i = w; i; --i, v >>= 8) p[i - 1] = (uint8_t)v;
}

static void pairs(uint32_t *word, unsigned bits, unsigned mask, unsigned pairs) {
    for (; pairs--; bits >>= 2, mask <<= 1) {
        if ((bits & 3) == 1) *word &= ~mask;
        if ((bits & 3) == 2) *word |= mask;
    }
}

/* There are four bytes per stereo sample frame. Keep fractional CPU ticks
 * across buffers, independent of the host device or wall clock. */
enum { AI_CLOCK = 48681812, CPU_CLOCK = 93750000 };

static void ai_start(n64 *s, uint64_t start, uint32_t addr, uint32_t bytes) {
    uint32_t div = (s->ai[4] & 0x3fff) + 1;
    uint64_t ticks = (uint64_t)(bytes / 4) * CPU_CLOCK * div + s->ai_phase;
    s->ai_phase = (uint32_t)(ticks % AI_CLOCK);
    s->ai_end = start + ticks / AI_CLOCK;
    s->ai[1] = bytes;
    s->ai[3] = 0x40000000u;
    s->audio(s, s->cpu.ram + addr, bytes, (AI_CLOCK + div / 2) / div);
}

static int ai_enqueue(n64 *s, uint32_t len) {
    uint32_t addr = s->ai[0] & 0xfffff8, bytes = len & 0x3fff8;
    if (!bytes) return 1;
    if (!(s->ai[2] & 1) || s->ai_bytes || (uint64_t)addr + bytes > s->cpu.ram_size) return 0;
    if (!s->ai_end) {
        ai_start(s, s->cpu.steps, addr, bytes);
    } else {
        s->ai_pending = addr;
        s->ai_bytes = bytes;
        s->ai[3] |= 0x80000000u;
    }
    return 1;
}

static uint32_t ai_remaining(const n64 *s) {
    if (s->cpu.steps >= s->ai_end) return 0;
    uint64_t pair = (uint64_t)CPU_CLOCK * 2 * ((s->ai[4] & 0x3fff) + 1);
    uint64_t ticks = (s->ai_end - s->cpu.steps) * AI_CLOCK;
    uint32_t remaining = (uint32_t)((ticks + pair - 1) / pair) * 8;
    return remaining < s->ai[1] ? remaining : s->ai[1];
}

static int board_read(r43 *c, uint32_t a, unsigned w, uint64_t *data) {
    n64 *s = c->host;
    if (a >= PIF && a + (uint64_t)w <= PIF + 64) {
        *data = read_be(s->pif + (a - PIF), w);
    } else if (a >= CART && (uint64_t)(a - CART) + w <= s->rom_size) {
        *data = read_be(s->rom + (a - CART), w);
    } else if (a >= 0x04000000 && a < 0x04002000) {
        *data = read_be(s->sp_mem + (a & 8191), w);
    } else if (w != 4) {
        return 0;
    } else if (a >= SPREG && a < SPREG + sizeof s->sp) {
        *data = s->sp[(a - SPREG) / 4];
        if (a == SPREG + 28) s->sp[7] = 1;
    } else if (a == 0x04080000) {
        *data = s->sp_pc;
    } else if (a >= DPREG && a < DPREG + sizeof s->dp) {
        *data = s->dp[(a - DPREG) / 4];
    } else if (a >= MIREG && a < MIREG + sizeof s->mi) {
        *data = s->mi[(a - MIREG) / 4];
    } else if (a >= VIREG && a < VIREG + sizeof s->vi) {
        *data = s->vi[(a - VIREG) / 4];
        if (a == VIREG + 16) {
            uint64_t ticks = c->steps % s->vi_period;
            *data = (ticks * 525 / s->vi_period & ~1u) | (s->fields & 1);
        }
    } else if (a >= AIREG && a < AIREG + sizeof s->ai) {
        *data = s->ai[(a - AIREG) / 4];
        if (s->audio && a == AIREG + 4) *data = ai_remaining(s);
    } else if (a >= PIREG && a < PIREG + sizeof s->pi) {
        *data = s->pi[(a - PIREG) / 4];
    } else if (a == SIREG || a == SIREG + 4 || a == SIREG + 16 || a == SIREG + 24) {
        *data = s->si[(a - SIREG) / 4];
    } else {
        return 0;
    }
    return 1;
}

static int cart_dma(n64 *s, uint32_t count) {
    uint32_t dram = s->pi[0] & 0xfffffe, cart = s->pi[1] & 0x1ffffffe;
    if (s->pi_end || cart < CART || (uint64_t)dram + count > s->cpu.ram_size ||
        (uint64_t)(cart - CART) + count > s->rom_size) return 0;
    memcpy(s->cpu.ram + dram, s->rom + (cart - CART), count);
    s->pi[0] = dram + count;
    s->pi[1] = cart + count;
    s->pi[4] |= 1;
    s->pi_end = s->cpu.steps + 32 + count;
    ++s->pi_count;
    s->pi_bytes += count;
    if (s->dma) s->dma(s, cart - CART, dram, count);
    return 1;
}

static int rsp_dma(n64 *s, int to_sp, uint32_t desc) {
    uint32_t dram = s->sp[1] & 0xfffff8, addr = s->sp[0] & 0x1ff8;
    unsigned length = (desc & 4088) + 8;
    unsigned rows = ((desc >> 12) & 255) + 1;
    for (unsigned i = 0; i < rows; ++i) {
        if ((uint64_t)dram + length > s->cpu.ram_size) return 0;
        for (unsigned j = 0; j < length; ++j) {
            uint8_t *p = s->sp_mem + ((addr & 4096) | ((addr + j) & 4095));
            if (to_sp) *p = s->cpu.ram[dram + j];
            else s->cpu.ram[dram + j] = *p;
        }
        addr = (addr & 4096) | ((addr + length) & 4095);
        dram += length + (desc >> 20);
    }
    s->sp[0] = addr;
    s->sp[1] = dram;
    return 1;
}

/* One controller, no accessories. Packets for absent devices report no response. */
static int joybus(n64 *s) {
    unsigned channel = 0;
    for (unsigned i = 0; i < 63; ) {
        uint8_t header = s->pif[i];
        if (header == 0xfe) break;
        if (header == 0xff) { ++i; continue; }
        if (header == 0 || header == 0xfd) { ++channel; ++i; continue; }
        if (i + 2 >= 63) return 0;
        unsigned tx = header & 63, rx = s->pif[i + 1] & 63;
        if (!tx || i + 2 + tx + rx > 63) return 0;
        uint8_t cmd = s->pif[i + 2];
        uint8_t *dst = s->pif + i + 2 + tx;
        if (!channel && (cmd == 0 || cmd == 0xff) && rx == 3) {
            dst[0] = 5; dst[1] = 0; dst[2] = 0;
        } else if (!channel && cmd == 1 && rx == 4) {
            put_be(dst, 4, s->joypad);
        } else {
            s->pif[i + 1] |= 0x80;
        }
        i += 2 + tx + rx;
        ++channel;
    }
    s->pif[63] = 0;
    return 1;
}

static int serial_dma(n64 *s, int to_pif, uint32_t addr) {
    uint32_t dram = s->si[0] & 0xfffff8;
    if (s->si_end || addr != PIF || (uint64_t)dram + 64 > s->cpu.ram_size) return 0;
    if (to_pif) memcpy(s->pif, s->cpu.ram + dram, 64);
    else {
        if (!joybus(s)) return 0;
        memcpy(s->cpu.ram + dram, s->pif, 64);
    }
    ++s->si_count;
    s->si[6] |= 1;
    s->si_end = s->cpu.steps + 256;
    return 1;
}

static int board_write(r43 *c, uint32_t a, unsigned w, uint64_t value) {
    n64 *s = c->host;
    uint32_t v = (uint32_t)value;
    if (a >= PIF && a + (uint64_t)w <= PIF + 64) {
        put_be(s->pif + (a - PIF), w, value);
    } else if (a >= 0x04000000 && a < 0x04002000) {
        put_be(s->sp_mem + (a & 8191), w, value);
    } else if (w != 4) {
        return 0;
    } else if (a == MIREG) {
        if (v & 0x800) s->mi[2] &= ~DP;
    } else if (a == MIREG + 12) {
        pairs(&s->mi[3], v, 1, 6);
    } else if (a >= VIREG && a < VIREG + sizeof s->vi) {
        if (a == VIREG + 16) s->mi[2] &= ~VI;
        else s->vi[(a - VIREG) / 4] = v;
        if (a == VIREG + 4) ++s->vi_updates;
    } else if (a >= PIREG && a < PIREG + sizeof s->pi) {
        if (a == PIREG + 8) return 0; /* cartridge writes unsupported */
        if (a == PIREG + 16) {
            if (v & 2) { s->mi[2] &= ~PI; s->pi[4] &= ~8u; }
            if (v & 1) { s->pi_end = 0; s->pi[4] = 0; }
        } else {
            s->pi[(a - PIREG) / 4] = v;
            if (a == PIREG + 12) return cart_dma(s, (v & 0xffffff) + 1);
        }
    } else if (a == SIREG) {
        s->si[0] = v;
    } else if (a == SIREG + 24) {
        s->mi[2] &= ~SI;
        s->si[6] &= ~0x1000u;
    } else if (a == SIREG + 4 || a == SIREG + 16) {
        return serial_dma(s, a == SIREG + 16, v);
    } else if (a >= AIREG && a < AIREG + sizeof s->ai) {
        if (s->audio) {
            if (a == AIREG + 4) return ai_enqueue(s, v);
            /* Mid-transfer pause and divider changes are not modeled. */
            if (s->ai_end && ((a == AIREG + 8 && !(v & 1)) ||
                (a == AIREG + 16 && ((v ^ s->ai[4]) & 0x3fff)))) return 0;
        }
        if (a == AIREG + 12) s->mi[2] &= ~AI;
        else s->ai[(a - AIREG) / 4] = v;
        if (a == AIREG + 4 && v) {
            s->ai[3] |= 0x40000000u;
            s->ai_end = c->steps + (v & 0x3fff8) * (uint64_t)(1 + (s->ai[4] & 0x3fff)) / 2;
        }
    } else if (a >= SPREG && a < SPREG + sizeof s->sp) {
        if (a == SPREG + 16) {
            pairs(&s->sp[4], v, 1, 1);
            if (v & 4) s->sp[4] &= ~2u;
            if (v & 8) s->mi[2] &= ~SP;
            if (v & 16) s->mi[2] |= SP;
            pairs(&s->sp[4], v >> 5, 32, 10);
            if (!(s->sp[4] & 1) && (v & 1)) {
                ++s->sp_count;
                return s->task && s->task(s);
            }
        } else if (a == SPREG + 28) {
            s->sp[7] = 0;
        } else {
            s->sp[(a - SPREG) / 4] = v;
            if (a == SPREG + 8 || a == SPREG + 12) return rsp_dma(s, a == SPREG + 8, v);
        }
    } else if (a == 0x04080000) {
        s->sp_pc = v;
    } else if (a == DPREG + 12) {
        pairs(&s->dp[3], v, 1, 3);
    } else {
        return 0;
    }
    return 1;
}

void n64_events(r43 *c) {
    n64 *s = c->host;
    if (c->steps >= s->vi_deadline) {
        ++s->fields;
        s->vi_deadline += s->vi_period;
        if (s->vi[3] < 525) s->mi[2] |= VI;
    }
    if (s->pi_end && c->steps >= s->pi_end) {
        s->pi_end = 0; s->pi[4] = 8; s->mi[2] |= PI;
    }
    if (s->si_end && c->steps >= s->si_end) {
        s->si_end = 0; s->si[6] = 0x1000; s->mi[2] |= SI;
    }
    while (s->ai_end && c->steps >= s->ai_end) {
        if (s->ai_bytes) {
            uint32_t bytes = s->ai_bytes;
            s->ai_bytes = 0;
            s->mi[2] |= AI; /* A full FIFO just made room. */
            ai_start(s, s->ai_end, s->ai_pending, bytes);
        } else {
            s->ai_end = 0; s->ai[3] = 0; s->ai[1] = 0;
            if (!s->audio) s->mi[2] |= AI;
        }
    }
    if (s->mi[2] & s->mi[3]) c->cp0[R43_CAUSE] |= 0x400;
    else c->cp0[R43_CAUSE] &= ~0x400u;
    uint32_t sr = c->cp0[R43_STATUS];
    if ((sr & 7) == 1 && (c->cp0[R43_CAUSE] & sr & 0xff00u)) {
        ++s->irq;
        c->cp0[R43_EPC] = c->pc;
        c->cp0[R43_STATUS] |= 2;
        c->cp0[R43_CAUSE] &= 0xff00u;
        c->pc = 0x80000180u;
        uint32_t from = s->vector & 0x1fffffffu;
        if (s->vector && (uint64_t)from + 16 <= c->ram_size &&
                !memcmp(c->ram + 0x180, c->ram + from, 16)) c->pc = s->vector;
    }
}

int n64_start(n64 *s, uint8_t *ram, size_t size, const uint8_t *cart, size_t length, uint32_t entry) {
    uint32_t offset = entry & 0x1fffffffu;
    if (!s || !ram || !cart || size < 0x400000 || size > 0x800000 || length < 0x101000 ||
        (entry >> 29) != 4 || (entry & 3) || offset + 0x100000 > size ||
        read_be(cart, 4) != 0x80371240u) return 0;
    memset(s, 0, sizeof *s);
    memset(ram, 0, size);
    memcpy(ram + offset, cart + 0x1000, 0x100000);
    r43 *c = &s->cpu;
    r43_reset(c, ram, size, entry);
    c->host = s; c->read = board_read; c->write = board_write; c->event = n64_events;
    s->rom = cart; s->rom_size = length;
    s->mi[1] = 0x02020102;
    s->sp[4] = 1;
    s->vi[3] = 1023;
    s->vi_deadline = s->vi_period = 1562500;
    c->cp0[R43_STATUS] = 0x34000000;
    c->cp0[15] = 0xb00;
    put_be(ram + 0x300, 4, 1); /* NTSC */
    put_be(ram + 0x308, 4, 0xb0000000);
    put_be(ram + 0x318, 4, size);
    return 1;
}
