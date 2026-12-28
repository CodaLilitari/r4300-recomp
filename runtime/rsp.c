/* A bounded subset of the RSP. SP DMA goes through the same checked board
 * interface as the main CPU. No task code, coefficient tables or commands
 * are compiled into the host. See docs/runtime.md for the supported subset. */
#include "rsp.h"

static int s16(uint32_t x) { return (int)((x & 65535u) ^ 32768u) - 32768; }

static uint16_t sat(int v) {
    return (uint16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

/* Bits 47..31 must all agree. Otherwise saturate the requested slice. */
static uint16_t slice(uint64_t acc, int low) {
    uint32_t upper = (uint32_t)(acc >> 31);
    if (upper == 0 || upper == 0x1ffff) return (uint16_t)(low ? acc : acc >> 16);
    if (low) return upper & 0x10000 ? 0 : 0xffff;
    return upper & 0x10000 ? 0x8000 : 0x7fff;
}

static int vector(n64_rsp *r, uint32_t w) {
    unsigned fn = w & 63, e = (w >> 21) & 15;
    unsigned vt = w >> 16 & 31, vs = w >> 11 & 31, vd = w >> 6 & 31;
    /* Select one element per pair, half or whole vector. Defer all writes
     * to vd until vt has been read, since a broadcast may alias vd. */
    unsigned mask = e < 2 ? 0 : e < 4 ? 1 : e < 8 ? 3 : 7;
    uint16_t selected[8];
    for (unsigned i = 0; i < 8; ++i) selected[i] = r->v[vt][(i & ~mask) | (e & mask)];
    if (fn <= 15) {
        /* Group each kind of product into its own loop. Leave only the
         * common 48-bit accumulator and output selection in the last pass. */
        const uint16_t *b = selected;
        const uint16_t *a = r->v[vs];
        int64_t product[8];
        switch (fn & 7) {
        case 0: /* VMULF / VMACF */
            for (unsigned i = 0; i < 8; ++i)
                product[i] = (int64_t)s16(a[i]) * s16(b[i]) * 2 + (fn ? 0 : 0x8000);
            break;
        case 4:
            for (unsigned i = 0; i < 8; ++i) product[i] = ((uint32_t)a[i] * b[i]) >> 16;
            break;
        case 5:
            for (unsigned i = 0; i < 8; ++i) product[i] = (int64_t)s16(a[i]) * b[i];
            break;
        case 6:
            for (unsigned i = 0; i < 8; ++i) product[i] = (int64_t)a[i] * s16(b[i]);
            break;
        case 7:
            for (unsigned i = 0; i < 8; ++i) product[i] = (int64_t)s16(a[i]) * s16(b[i]) * 65536;
            break;
        default: return 0;
        }
        for (unsigned i = 0; i < 8; ++i) {
            uint64_t acc = (fn & 8 ? r->acc[i] : 0) + (uint64_t)product[i];
            r->acc[i] = acc & UINT64_C(0xffffffffffff);
            r->v[vd][i] = slice(r->acc[i], (fn & 5) == 4);
        }
        return 1;
    }
    if (fn == 0x10 || fn == 0x11) {
        int sign = fn == 0x10 ? 1 : -1;
        for (unsigned i = 0; i < 8; ++i) {
            int v = s16(r->v[vs][i]) + sign * (s16(selected[i]) + ((r->vco >> i) & 1));
            r->acc[i] = (r->acc[i] & ~UINT64_C(0xffff)) | (uint16_t)v;
            r->v[vd][i] = sat(v);
        }
        r->vco = 0;
        return 1;
    }
    uint16_t co = 0, cc = 0;
    for (unsigned i = 0; i < 8; ++i) {
        unsigned a = r->v[vs][i], b = selected[i];
        int x = s16(a), y = s16(b);
        uint64_t acc = r->acc[i];
        unsigned bit = 1u << i, carry = !!(r->vco & bit), ne = !!(r->vco & (bit << 8));
        int v;
        switch (fn) {
        case 0x14: /* VADDC */
            v = (int)(a + b);
            if (v > 65535) co |= bit;
            break;
        case 0x15: /* VSUBC */
            v = (int)a - (int)b;
            if (a < b) co |= bit;
            if (a != b) co |= bit << 8;
            break;
        case 0x1d: /* VSAR reads a slice without modifying the accumulator. */
            r->v[vd][i] = e >= 8 && e <= 10 ? (uint16_t)(acc >> ((10 - e) * 16)) : 0;
            continue;
        case 0x20: case 0x23: { /* VLT / VGE consume a preceding fractional borrow. */
            int less = x < y || (x == y && carry && ne);
            if (less == (fn == 0x20)) cc |= bit;
            v = cc & bit ? x : y;
            break;
        }
        case 0x24: { /* VCL: refine the previous sign and equality masks. */
            int le = !!(r->vcc & bit), ge = !!(r->vcc & (bit << 8));
            if (carry) {
                if (!ne) le = r->vce & bit ? a + b <= 65536 : a + b == 0;
                v = le ? -y : x;
            } else {
                if (!ne) ge = a >= b;
                v = ge ? y : x;
            }
            if (le) cc |= bit;
            if (ge) cc |= bit << 8;
            break;
        }
        case 0x28: v = (int)(a & b); break;
        case 0x2a: v = (int)(a | b); break;
        case 0x2c: v = (int)(a ^ b); break;
        default: return 0;
        }
        r->acc[i] = (acc & ~UINT64_C(0xffff)) | (uint16_t)v;
        r->v[vd][i] = (uint16_t)v;
    }
    if ((fn >= 0x14 && fn <= 0x15) || (fn >= 0x20 && fn <= 0x24)) r->vco = co;
    if (fn >= 0x20 && fn <= 0x24) r->vcc = cc;
    if (fn == 0x24) r->vce = 0;
    return 1;
}

/* Vector element indices on loads, stores and scalar transfers count bytes,
 * starting with the high byte of lane zero, independent of host endianness. */
static uint8_t get_byte(const uint16_t *v, unsigned n) {
    return (uint8_t)(v[n >> 1 & 7] >> ((n & 1) ? 0 : 8));
}
static void set_byte(uint16_t *v, unsigned n, uint8_t value) {
    if (n >= 16) return;
    unsigned i = n >> 1;
    if (n & 1) v[i] = (uint16_t)((v[i] & 0xff00) | value);
    else v[i] = (uint16_t)((v[i] & 0xff) | value << 8);
}
static int vector_io(uint8_t *d, uint16_t *v, uint32_t base, uint32_t w, int store) {
    unsigned op = w >> 11 & 31, e = w >> 7 & 15;
    if (op > 5 || (store && op == 5)) return 0;
    unsigned len = 1u << (op > 4 ? 4 : op);
    unsigned addr = base + (((w & 127) ^ 64) - 64) * len;
    if (op == 4) len -= addr & 15; /* LQV / SQV stop at the next 16-byte boundary. */
    if (op == 5) { /* LRV fills the trailing bytes from the previous aligned block. */
        len = addr & 15;
        addr &= ~15u;
        e += 16 - len;
    }
    /* The common path moves intact 16-bit elements. Odd element indices,
     * partial lanes and wrapping transfers use the byte-at-a-time path. */
    if (!(e & 1) && (len == 8 || len == 16) && e + len <= 16 && (addr & 4095) + len <= 4096) {
        uint8_t *p = d + (addr & 4095);
        v += e >> 1;
        if (store) {
            for (unsigned i = 0; i < len / 2; ++i) {
                p[2*i] = (uint8_t)(v[i] >> 8);
                p[2*i+1] = (uint8_t)v[i];
            }
        } else {
            for (unsigned i = 0; i < len / 2; ++i) v[i] = (uint16_t)(p[2*i] << 8 | p[2*i+1]);
        }
        return 1;
    }
    for (unsigned i = 0; i < len; ++i) {
        unsigned p = (addr + i) & 4095;
        if (store) d[p] = get_byte(v, e + i);
        else set_byte(v, e + i, d[p]);
    }
    return 1;
}

static uint32_t load(const uint8_t *d, uint32_t addr, unsigned len) {
    uint32_t value = 0;
    for (unsigned i = 0; i < len; ++i) value = value << 8 | d[(addr + i) & 4095];
    return value;
}

static int system_io(n64 *s, uint32_t rs, uint32_t rd, uint32_t *reg) {
    uint32_t addr = rd < 8 ? 0x04040000 + rd * 4 : 0x04100000 + (rd - 8) * 4;
    if (rs == 0 && rd < 16) {
        uint64_t value;
        if (!s->cpu.read(&s->cpu, addr, 4, &value)) return 0;
        *reg = (uint32_t)value;
        return 1;
    }
    /* A running RSP must not recursively dispatch another task. */
    if (rs != 4 || rd >= 8 || (rd == 4 && (*reg & 1))) return 0;
    return s->cpu.write(&s->cpu, addr, 4, *reg);
}

rsp_result n64_rsp_run(n64 *s, n64_rsp *r, uint32_t budget) {
    uint32_t pc = s->sp_pc & 4092, next = (pc + 4) & 4095;
    uint8_t *d = s->sp_mem;
    uint32_t *g = r->g;
    g[0] = 0;
    r->count = 0;
    while (r->count < budget) {
        const uint8_t *ins = d + 4096 + pc;
        uint32_t w = (uint32_t)ins[0] << 24 | ins[1] << 16 | ins[2] << 8 | ins[3];
        r->pc = pc;
        r->word = w;
        ++r->count;
        /* The instruction already in the pipeline is the branch delay slot. */
        pc = next;
        next = (pc + 4) & 4095;
        unsigned rs = w >> 21 & 31, rt = w >> 16 & 31, rd = w >> 11 & 31;
        unsigned shift = w >> 6 & 31, op = w >> 26, e = w >> 7 & 15;
        uint32_t a = g[rs], b = g[rt], imm = (uint32_t)s16(w), addr = a + imm;
        int take = 0;
        switch (op) {
        case 0:
            switch (w & 63) {
            case 0x00: g[rd] = b << shift; break;
            case 0x02: g[rd] = b >> shift; break;
            case 0x04: g[rd] = b << (a & 31); break;
            case 0x06: g[rd] = b >> (a & 31); break;
            case 0x08: case 0x09:
                if ((w & 63) == 9) g[rd] = 4096 | next;
                next = a & 4092;
                break;
            case 0x0d:
                s->sp[4] |= 3;
                if (s->sp[4] & 0x40) s->mi[2] |= 1;
                s->sp_pc = pc;
                return RSP_BREAK;
            case 0x20: case 0x21: g[rd] = a + b; break;
            case 0x22: case 0x23: g[rd] = a - b; break;
            case 0x24: g[rd] = a & b; break;
            case 0x25: g[rd] = a | b; break;
            case 0x26: g[rd] = a ^ b; break;
            default: return RSP_OPCODE;
            }
            break;
        case 1:
            if (rt > 1) return RSP_OPCODE;
            take = (a >> 31) != rt;
            break;
        case 2: case 3:
            if (op == 3) g[31] = 4096 | next;
            next = (w << 2) & 4095;
            break;
        case 4: take = a == b; break;
        case 5: take = a != b; break;
        case 6: take = !a || a >> 31; break;
        case 7: take = a && !(a >> 31); break;
        case 8: case 9: g[rt] = addr; break;
        case 12: g[rt] = a & (w & 65535); break;
        case 13: g[rt] = a | (w & 65535); break;
        case 14: g[rt] = a ^ (w & 65535); break;
        case 15: g[rt] = w << 16; break;
        case 16:
            if (!system_io(s, rs, rd, &g[rt])) return RSP_DEVICE;
            break;
        case 18:
            if (rs >= 16) {
                if (!vector(r, w)) return RSP_OPCODE;
            } else if (rs == 4) {
                set_byte(r->v[rd], e, (uint8_t)(b >> 8));
                set_byte(r->v[rd], e + 1, (uint8_t)b);
            } else if (!rs) {
                g[rt] = (uint32_t)s16(get_byte(r->v[rd], e) << 8 | get_byte(r->v[rd], e + 1));
            } else return RSP_OPCODE;
            break;
        case 32: g[rt] = (load(d, addr, 1) ^ 128u) - 128u; break;
        case 33: g[rt] = (uint32_t)s16(load(d, addr, 2)); break;
        case 35: g[rt] = load(d, addr, 4); break;
        case 36: g[rt] = load(d, addr, 1); break;
        case 37: g[rt] = load(d, addr, 2); break;
        case 40: case 41: case 43:
            for (unsigned i = 0; i <= (op & 3); ++i, b >>= 8)
                d[(addr + (op & 3) - i) & 4095] = (uint8_t)b;
            break;
        case 50: case 58:
            if (!vector_io(d, r->v[rt], a, w, op == 58)) return RSP_OPCODE;
            break;
        default: return RSP_OPCODE;
        }
        if (take) next = (pc + imm * 4) & 4095;
        g[0] = 0;
    }
    return RSP_LIMIT;
}
