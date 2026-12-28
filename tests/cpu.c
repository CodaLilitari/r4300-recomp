#include <assert.h>
#include <string.h>
#include "r43.h"
#include "entries.h"

static uint8_t ram[256];
static r43 cpu;
static void init(unsigned n) {
    memset(ram, 0, sizeof ram);
    r43_reset(&cpu, ram, sizeof ram, roots[n]);
    cpu.g[4] = r43_word(0x80000000u);
}

static void expect(r43_reason reason) {
    assert(r43_run(&cpu, &r43_compiled, 100) == reason);
}

int main(void) {
    uint64_t *g = cpu.g;
    init(0); expect(R43_BREAK);
    assert(g[0] == 0 && g[1] == UINT64_MAX - 1 && g[2] == UINT64_MAX - 15);
    init(1); expect(R43_BREAK);
    assert(g[1] == 0 && g[2] == 7);
    init(2); expect(R43_BREAK);
    assert(g[3] == 0 && cpu.steps == 3);
    init(3); g[4] = roots[3] + 8; expect(R43_BREAK);
    assert(g[2] == r43_word(roots[3] + 8) && g[2] == g[4]);
    init(4); g[1] = 0x80ff1234; expect(R43_BREAK);
    assert(ram[0] == 0x80 && ram[3] == 0x34 && g[2] == (uint64_t)-128 && g[3] == 0x80ff1234u);
    init(5); for (int i = 0; i < 8; ++i) ram[i] = (uint8_t)i;
    expect(R43_BREAK);
    assert(g[1] == 0x01020304 && ram[8] == 0 && ram[13] == 0 && !memcmp(ram+1, ram+9, 4));
    init(6); g[1] = 99; expect(R43_UNALIGNED);
    assert(g[1] == 99 && cpu.bad == 0x80000001u);
    init(7); g[1] = INT32_MAX; expect(R43_OVERFLOW); assert(g[1] == INT32_MAX);
    init(8); expect(R43_BREAK); assert(g[1] == 1 && g[2] == 0 && ram[3] == 8);
    init(9); expect(R43_OPCODE);
    init(10); g[1] = 2;
    assert(r43_run(&cpu, &r43_compiled, 1) == R43_LIMIT && cpu.steps == 2);
    expect(R43_BREAK); assert(g[1] == UINT64_MAX);
    init(11); g[1] = UINT64_C(0xfedcba989abcdef0);
    expect(R43_BREAK); assert(g[1] == g[2]);
    init(12); g[1] = 0x3f800000; expect(R43_BREAK); assert(g[2] == 0x40000000);
    init(13); expect(R43_UNALIGNED);
    init(14); expect(R43_BAD_DELAY);
    init(15); expect(R43_BREAK); assert(cpu.bad == 0xabcde);
    init(16); expect(R43_BAD_DELAY);
    init(0); cpu.pc = 0x88000000u; expect(R43_UNMAPPED_CODE);
    r43_mult(&cpu, UINT64_MAX, UINT64_MAX, 64, 0);
    assert(cpu.hi == UINT64_MAX - 1 && cpu.lo == 1);
    r43_mult(&cpu, UINT64_MAX, 2, 64, 1);
    assert(cpu.hi == UINT64_MAX && cpu.lo == UINT64_MAX - 1);
    r43_div(&cpu, (uint64_t)-5, 2, 32, 1);
    assert(cpu.lo == (uint64_t)-2 && cpu.hi == UINT64_MAX);
    r43_div(&cpu, 5, 0, 64, 0); assert(cpu.lo == UINT64_MAX && cpu.hi == 5);
    return 0;
}
