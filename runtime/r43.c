/* Bounded block dispatcher. The runtime has no instruction decoder. */
#include "r43.h"
#include <string.h>

void r43_reset(r43 *c, uint8_t *ram, size_t size, uint32_t pc) {
    memset(c, 0, sizeof *c);
    c->ram = ram;
    c->ram_size = size;
    c->pc = pc;
    c->reservation = UINT32_MAX;
    c->cp0[R43_RANDOM] = 31;
}

const char *r43_reason_name(r43_reason code) {
    static const char *const names[] = {
        "ok", "budget", "unmapped-code", "unsupported-opcode", "invalid-delay",
        "unaligned", "address", "arithmetic-overflow", "trap", "break",
        "syscall", "coprocessor", "tlb", "host"
    };
    return (unsigned)code < (sizeof names / sizeof *names) ? names[code] : "invalid";
}

void r43_fail(r43 *c, r43_reason why, uint32_t detail) {
    if (c->stop == R43_OK) {
        c->stop = why;
        c->bad = detail;
    }
}

static r43_code lookup(const r43_program *p, uint32_t pc) {
    size_t lo = 0, hi = p->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (p->blocks[mid].address == pc) return p->blocks[mid].fn;
        if (p->blocks[mid].address < pc) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

r43_reason r43_run(r43 *c, const r43_program *p, uint64_t budget) {
    const uint64_t start = c->steps;
    /* Cache only host function pointers. A bank switch invalidates a hit
     * even if the very next block starts at the same virtual address. */
    struct cache { uint32_t pc; const r43_program *owner; r43_code fn; };
    struct cache cache[2048] = {{0}};
    if (c->stop == R43_LIMIT) c->stop = R43_OK;
    while (!c->stop) {
        if (c->steps - start >= budget) { c->stop = R43_LIMIT; break; }
        c->g[0] = 0;
        if (c->event) c->event(c);
        if (c->stop) break;
        const r43_program *owner =
            c->pc >= c->overlay_base && c->pc < c->overlay_end ? c->overlay : p;
        struct cache *hit = &cache[((c->pc >> 2) ^ (c->pc >> 13)) & 2047];
        if (owner != hit->owner || hit->pc != c->pc) {
            hit->owner = owner;
            hit->pc = c->pc;
            hit->fn = owner ? lookup(owner, c->pc) : NULL;
        }
        r43_code fn = hit->fn;
        if (!fn) {
            r43_fail(c, R43_UNMAPPED_CODE, c->pc);
            break;
        }
        ++c->blocks;
        fn(c);
    }
    return c->stop;
}

/* Big endian data access. Direct segments and paired, valid TLB entries. */
static uint32_t translate(r43 *c, uint32_t a, unsigned w, int store) {
    if (!(w == 1 || w == 2 || w == 4 || w == 8) || (a & (w - 1))) {
        r43_fail(c, R43_UNALIGNED, a);
        return 0;
    }
    if ((a >> 30) == 2) return a & 0x1fffffffu;
    for (unsigned i = 0; i < 32; ++i) {
        r43_tlb *e = &c->tlb[i];
        uint32_t mask = e->mask | 0x1fffu;
        if (!e->valid || ((a ^ e->hi) & ~mask)) continue;
        if (!(e->lo[0] & e->lo[1] & 1) && ((e->hi ^ c->cp0[R43_HI]) & 255)) continue;
        uint32_t lo = e->lo[!!(a & ((mask + 1u) >> 1))];
        if (!(lo & 2) || (store && !(lo & 4))) break;
        return (((lo >> 6) << 12) & ~(mask >> 1)) | (a & (mask >> 1));
    }
    r43_fail(c, R43_BAD_TLB, a);
    return 0;
}

uint64_t r43_load(r43 *c, uint32_t a, unsigned w) {
    uint32_t p = translate(c, a, w, 0);
    if (c->stop) return 0;
    uint64_t data = 0;
    if ((uint64_t)p + w <= c->ram_size) {
        for (unsigned i = 0; i < w; ++i) data = data << 8 | c->ram[p + i];
    } else if (!c->read || !c->read(c, p, w, &data)) {
        r43_fail(c, R43_ADDRESS, a);
    }
    return data;
}

void r43_store(r43 *c, uint32_t a, unsigned w, uint64_t value) {
    uint32_t p = translate(c, a, w, 1);
    if (c->stop) return;
    if ((c->reservation & ~15u) == (p & ~15u)) c->reservation = UINT32_MAX;
    if ((uint64_t)p + w <= c->ram_size) {
        for (unsigned i = w; i; --i, value >>= 8) c->ram[p + i - 1] = (uint8_t)value;
    } else if (!c->write || !c->write(c, p, w, value)) {
        r43_fail(c, R43_ADDRESS, a);
    }
}

uint64_t r43_linked(r43 *c, uint32_t a, unsigned w) {
    uint64_t value = r43_load(c, a, w);
    if (!c->stop) c->reservation = translate(c, a, w, 0);
    return value;
}

uint64_t r43_conditional(r43 *c, uint32_t a, unsigned w, uint64_t value) {
    int ok = translate(c, a, w, 1) == c->reservation;
    c->reservation = UINT32_MAX;
    if (ok && !c->stop) r43_store(c, a, w, value);
    return ok && !c->stop;
}

uint64_t r43_merge(r43 *c, uint32_t a, unsigned w, int left, uint64_t prev) {
    unsigned i = a & (w - 1);
    uint64_t value = r43_load(c, a - i, w);
    unsigned n = 8 * (left ? i : w - 1 - i);
    uint64_t mask = UINT64_MAX >> (64 - w * 8);
    if (left) return (prev & ~(mask << n)) | (value << n);
    return (prev & ~(mask >> n)) | (value >> n);
}

void r43_partial(r43 *c, uint32_t a, unsigned w, int left, uint64_t value) {
    unsigned i = a & (w - 1);
    /* Byte writes avoid an unwanted read from a mapped device. */
    for (unsigned j = left ? i : 0; j < (left ? w : i + 1) && !c->stop; ++j) {
        unsigned shift = 8 * (left ? w - 1 - j + i : i - j);
        r43_store(c, a - i + j, 1, (value >> shift) & 255u);
    }
}

uint64_t r43_checked(r43 *c, uint64_t a, uint64_t b, unsigned bits, int sub) {
    uint64_t v = sub ? a - b : a + b;
    if (((v ^ a) & (sub ? a ^ b : ~(a ^ b))) & (UINT64_C(1) << (bits - 1)))
        r43_fail(c, R43_OVERFLOW, c->pc);
    return bits == 32 ? r43_word((uint32_t)v) : v;
}

void r43_mult(r43 *c, uint64_t a, uint64_t b, unsigned bits, int sign) {
    if (bits == 32) {
        a = sign ? r43_word((uint32_t)a) : (uint32_t)a;
        b = sign ? r43_word((uint32_t)b) : (uint32_t)b;
        uint64_t v = a * b;
        c->lo = r43_word((uint32_t)v);
        c->hi = r43_word((uint32_t)(v >> 32));
        return;
    }
    uint64_t a0 = (uint32_t)a, b0 = (uint32_t)b, a1 = a >> 32, b1 = b >> 32;
    uint64_t m = (a0 * b0 >> 32) + (uint32_t)(a0 * b1) + (uint32_t)(a1 * b0);
    c->lo = a * b;
    c->hi = a1 * b1 + (a0 * b1 >> 32) + (a1 * b0 >> 32) + (m >> 32);
    if (sign && a >> 63) c->hi -= b;
    if (sign && b >> 63) c->hi -= a;
}

void r43_div(r43 *c, uint64_t a, uint64_t b, unsigned bits, int sign) {
    if (bits == 32) {
        a = sign ? r43_word((uint32_t)a) : (uint32_t)a;
        b = sign ? r43_word((uint32_t)b) : (uint32_t)b;
    }
    int na = sign && a >> 63, nb = sign && b >> 63;
    uint64_t aa = na ? 0 - a : a, bb = nb ? 0 - b : b;
    uint64_t quotient = bb ? aa / bb : UINT64_MAX;
    uint64_t remainder = bb ? aa % bb : aa;
    c->lo = na != nb ? 0 - quotient : quotient;
    c->hi = na ? 0 - remainder : remainder;
    if (bits == 32) {
        c->lo = r43_word((uint32_t)c->lo);
        c->hi = r43_word((uint32_t)c->hi);
    }
}

void r43_cop_write(r43 *c, unsigned reg, uint32_t v) {
    if (reg == R43_COMPARE) c->cp0[R43_CAUSE] &= ~0x8000u;
    if (reg == R43_WIRED) c->cp0[R43_RANDOM] = 31;
    if (reg == R43_CAUSE) v = (v & 0x300u) | (c->cp0[reg] & ~0x300u);
    c->cp0[reg] = v;
}

void r43_tlb_op(r43 *c, int op) {
    uint32_t *regs = c->cp0;
    unsigned idx = regs[op == R43_TLBWR ? R43_RANDOM : R43_INDEX] & 31;
    r43_tlb *e = &c->tlb[idx];
    if (op == R43_TLBP) {
        regs[R43_INDEX] = 0x80000000u;
        for (unsigned i = 0; i < 32; ++i) {
            e = &c->tlb[i];
            uint32_t delta = regs[R43_HI] ^ e->hi;
            if (e->valid && !(delta & ~(e->mask | 0x1fffu)) &&
                    (!(delta & 255) || (e->lo[0] & e->lo[1] & 1))) {
                regs[R43_INDEX] = i;
                break;
            }
        }
    } else if (op == R43_TLBR) {
        regs[R43_HI] = e->hi;
        regs[R43_LO0] = e->lo[0]; regs[R43_LO1] = e->lo[1];
        regs[R43_MASK] = e->mask;
    } else {
        e->hi = regs[R43_HI];
        e->lo[0] = regs[R43_LO0]; e->lo[1] = regs[R43_LO1];
        e->mask = regs[R43_MASK] & 0x01ffe000u;
        e->valid = 1;
        if (op == R43_TLBWR)
            regs[R43_RANDOM] = idx <= regs[R43_WIRED] ? 31 : idx - 1;
    }
}

void r43_eret(r43 *c) {
    uint32_t *sr = &c->cp0[R43_STATUS];
    int error = !!(*sr & 4);
    c->pc = c->cp0[error ? R43_ERROREPC : R43_EPC];
    *sr &= ~(error ? 4u : 2u);
    c->reservation = UINT32_MAX;
}
