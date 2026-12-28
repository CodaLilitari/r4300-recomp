/* Host IEEE-754 approximation. No floating-point environment or exception emulation. */
#include "r43.h"
#include <string.h>
#include <math.h>

static int full(const r43 *c) { return !!(c->cp0[R43_STATUS] & (1u << 26)); }

uint32_t r43_f32(const r43 *c, unsigned i) {
    if (!full(c) && (i & 1)) return (uint32_t)(c->f[i - 1] >> 32);
    return (uint32_t)c->f[i];
}

void r43_set32(r43 *c, unsigned i, uint32_t v) {
    if (!full(c) && (i & 1)) {
        c->f[i - 1] = (uint32_t)c->f[i - 1] | ((uint64_t)v << 32);
    } else {
        c->f[i] = (c->f[i] & UINT64_C(0xffffffff00000000)) | v;
    }
}

uint64_t r43_f64(r43 *c, unsigned i) {
    if (!full(c) && (i & 1)) r43_fail(c, R43_COP, i);
    return c->f[i];
}

void r43_set64(r43 *c, unsigned i, uint64_t v) {
    if (!full(c) && (i & 1)) r43_fail(c, R43_COP, i);
    if (!c->stop) c->f[i] = v;
}

double r43_real(r43 *c, unsigned i, unsigned fmt) {
    if (fmt == 16 || fmt == 20) {
        uint32_t bits = r43_f32(c, i);
        if (fmt == 20) return (double)(int32_t)bits;
        float value;
        memcpy(&value, &bits, sizeof value);
        return value;
    }
    uint64_t bits = r43_f64(c, i);
    if (fmt == 21) return (double)(int64_t)bits;
    double value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

void r43_put_real(r43 *c, unsigned i, unsigned fmt, double value) {
    if (c->stop) return;
    if (fmt == 16) {
        float v = (float)value;
        uint32_t bits;
        memcpy(&bits, &v, sizeof bits);
        r43_set32(c, i, bits);
    } else {
        uint64_t bits;
        memcpy(&bits, &value, sizeof bits);
        r43_set64(c, i, bits);
    }
}

void r43_fcmp(r43 *c, double a, double b, unsigned cond) {
    int unordered = isnan(a) || isnan(b);
    int yes = ((cond & 4) && a < b) || ((cond & 2) && a == b) || ((cond & 1) && unordered);
    c->fcsr = (c->fcsr & ~(1u << 23)) | ((unsigned)yes << 23);
}

void r43_convert(r43 *c, unsigned i, unsigned bits, double v, unsigned mode) {
    switch (mode & 3) {
        case 0: v = nearbyint(v); break;
        case 1: v = trunc(v); break;
        case 2: v = ceil(v); break;
        case 3: v = floor(v); break;
    }
    double limit = bits == 32 ? 2147483648.0 : 9223372036854775808.0;
    if (!isfinite(v) || v < -limit || v >= limit) {
        r43_fail(c, R43_COP, i);
    } else if (bits == 32) {
        r43_set32(c, i, (uint32_t)(int32_t)v);
    } else {
        r43_set64(c, i, (uint64_t)(int64_t)v);
    }
}
