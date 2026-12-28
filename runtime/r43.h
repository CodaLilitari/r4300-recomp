/* r4300-recomp. Host contract for ahead-of-time generated blocks. */
#ifndef R43_H
#define R43_H
#include <stdint.h>
#include <stddef.h>
#include <limits.h>

typedef struct r43 r43;
typedef void (*r43_code)(r43 *);
typedef struct { uint32_t address; r43_code fn; } r43_block;
typedef struct { const r43_block *blocks; size_t count; } r43_program;
extern const r43_program r43_compiled;

typedef enum {
    R43_OK, R43_LIMIT, R43_UNMAPPED_CODE, R43_OPCODE, R43_BAD_DELAY,
    R43_UNALIGNED, R43_ADDRESS, R43_OVERFLOW, R43_TRAP, R43_BREAK,
    R43_SYSCALL, R43_COP, R43_BAD_TLB, R43_HOST
} r43_reason;

typedef struct {
    uint32_t hi, lo[2], mask;
    int valid;
} r43_tlb;

struct r43 {
    uint64_t g[32], hi, lo, f[32];
    uint32_t cp0[32], fcsr;
    r43_tlb tlb[32];
    uint32_t pc, bad, reservation;
    uint64_t steps, blocks, cache_ops;
    r43_reason stop;
    uint8_t *ram;
    size_t ram_size;
    void *host;
    /* A missing mapping is a fault. An event may redirect pc before a block. */
    int (*read)(r43 *, uint32_t, unsigned, uint64_t *);
    int (*write)(r43 *, uint32_t, unsigned, uint64_t);
    void (*event)(r43 *);
    /* One bank may be installed at a time, over a disjoint window of code. */
    const r43_program *overlay;
    uint32_t overlay_base, overlay_end;
};

enum { R43_INDEX=0, R43_RANDOM=1, R43_LO0=2, R43_LO1=3, R43_MASK=5,
       R43_WIRED=6, R43_COUNT=9, R43_HI=10, R43_COMPARE=11, R43_STATUS=12,
       R43_CAUSE=13, R43_EPC=14, R43_ERROREPC=30 };
enum { R43_TLBR, R43_TLBWI, R43_TLBWR, R43_TLBP };

void r43_reset(r43 *, uint8_t *, size_t, uint32_t);
const char *r43_reason_name(r43_reason);
r43_reason r43_run(r43 *, const r43_program *, uint64_t);
void r43_fail(r43 *, r43_reason, uint32_t);
uint64_t r43_load(r43 *, uint32_t, unsigned);
void r43_store(r43 *, uint32_t, unsigned, uint64_t);
uint64_t r43_merge(r43 *, uint32_t, unsigned, int, uint64_t);
void r43_partial(r43 *, uint32_t, unsigned, int, uint64_t);
uint64_t r43_linked(r43 *, uint32_t, unsigned);
uint64_t r43_conditional(r43 *, uint32_t, unsigned, uint64_t);
uint64_t r43_checked(r43 *, uint64_t, uint64_t, unsigned, int);
void r43_mult(r43 *, uint64_t, uint64_t, unsigned, int);
void r43_div(r43 *, uint64_t, uint64_t, unsigned, int);
void r43_cop_write(r43 *, unsigned, uint32_t);
void r43_tlb_op(r43 *, int);
void r43_eret(r43 *);

static inline uint64_t r43_word(uint32_t v) {
    return (v ^ UINT32_C(0x80000000)) - UINT64_C(0x80000000);
}
static inline uint64_t r43_sra(uint64_t value, unsigned n) {
    return value >> 63 ? ~(~value >> n) : value >> n;
}
static inline uint64_t r43_sign(uint64_t v, unsigned bits) {
    uint64_t sign = UINT64_C(1) << (bits - 1);
    return (v ^ sign) - sign;
}
static inline int r43_lt(uint64_t a, uint64_t b) {
    return (a ^ (UINT64_C(1) << 63)) < (b ^ (UINT64_C(1) << 63));
}
static inline void r43_tick(r43 *c, uint32_t pc) {
    c->pc = pc;
    ++c->steps;
    if (!(c->steps & 1) && ++c->cp0[R43_COUNT] == c->cp0[R43_COMPARE])
        c->cp0[R43_CAUSE] |= 0x8000u;
}

uint32_t r43_f32(const r43 *, unsigned);
void r43_set32(r43 *, unsigned, uint32_t);
uint64_t r43_f64(r43 *, unsigned);
void r43_set64(r43 *, unsigned, uint64_t);
double r43_real(r43 *, unsigned, unsigned);
void r43_put_real(r43 *, unsigned, unsigned, double);
void r43_fcmp(r43 *, double, double, unsigned);
void r43_convert(r43 *, unsigned, unsigned, double, unsigned);
#endif
