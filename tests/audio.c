/* Synthetic signal-processor programs and stereo DMA. No client data. */
#include <assert.h>
#include <string.h>
#include "rsp.h"

static n64 s;
static n64_rsp r;
static uint8_t ram[4194304], cart[0x101000] = {0x80, 0x37, 0x12, 0x40};
static uint32_t calls, length, offset, rate;
static uint8_t first[8];

static void capture(n64 *board, const uint8_t *p, uint32_t bytes, uint32_t hz) {
    assert(board == &s && bytes >= 8);
    ++calls;
    length = bytes;
    offset = (uint32_t)(p - ram);
    rate = hz;
    memcpy(first, p, sizeof first);
}

static int write_ai(uint32_t reg, uint32_t value) {
    return s.cpu.write(&s.cpu, 0x04500000 + 4 * reg, 4, value);
}

static uint32_t read_ai(uint32_t reg) {
    uint64_t value;
    assert(s.cpu.read(&s.cpu, 0x04500000 + 4 * reg, 4, &value));
    return (uint32_t)value;
}

static void fifo(void) {
    s.audio = capture;
    assert(write_ai(4, 2207));
    assert(!write_ai(1, 8)); /* disabled */
    assert(write_ai(2, 1) && write_ai(1, 7) && !calls);
    assert(write_ai(0, sizeof ram - 8) && !write_ai(1, 16));
    assert(write_ai(0, 0x1000007) && write_ai(1, 0x40000 + 1411));
    assert(calls == 1 && offset == 0 && length == 1408 && rate == 22048);
    assert(read_ai(1) == 1408 && read_ai(3) == 0x40000000u);
    assert(!write_ai(2, 0) && !write_ai(4, 123));
    assert(write_ai(0, 32) && write_ai(1, 1472));
    assert(calls == 1 && read_ai(3) == 0xc0000000u && !write_ai(1, 64));
    uint64_t end = s.ai_end;
    assert(end == (UINT64_C(93750000) * 352 * 2208) / 48681812);
    s.cpu.steps = end / 2;
    assert(read_ai(1) == 712); /* just before the last pair of the first half */
    assert(write_ai(0, 128)); /* cannot retarget pending transfer */
    ram[32] = 0xa5; /* borrowed at activation */
    s.cpu.steps = end - 1;
    n64_events(&s.cpu);
    assert(read_ai(1) == 8 && calls == 1 && !(s.mi[2] & 4));
    s.cpu.steps += 12;
    n64_events(&s.cpu);
    assert(calls == 2 && offset == 32 && first[0] == 0xa5 && length == 1472);
    assert(s.ai_end == (UINT64_C(93750000) * (352 + 368) * 2208) / 48681812);
    assert(read_ai(3) == 0x40000000u && (s.mi[2] & 4));
    assert(write_ai(3, 0) && !(s.mi[2] & 4));
    s.cpu.steps = s.ai_end;
    n64_events(&s.cpu);
    assert(!read_ai(1) && !read_ai(3) && !s.ai_end && !(s.mi[2] & 4));
    assert(write_ai(1, 8) && write_ai(1, 8));
    s.cpu.steps += 20000; /* one late poll retires both entries */
    n64_events(&s.cpu);
    assert(calls == 4 && !s.ai_end && !read_ai(3) && (s.mi[2] & 4));
}

static void put(unsigned pc, uint32_t w) {
    for (unsigned i = 0; i < 4; ++i) s.sp_mem[4096 + pc + i] = (uint8_t)(w >> (24 - 8*i));
}

static void start(void) {
    s.sp_pc = 0;
    s.sp[4] = 0x40; /* interrupt on break */
    s.mi[2] = 0;
}

static uint32_t vu(unsigned fn, unsigned vd, unsigned vs, unsigned vt, unsigned e) {
    return 0x4a000000u | e << 21 | vt << 16 | vs << 11 | vd << 6 | fn;
}

static void one(uint32_t w) {
    put(0, w);
    put(4, 13);
    start();
    assert(n64_rsp_run(&s, &r, 2) == RSP_BREAK);
    assert(r.count == 2 && r.pc == 4 && s.sp_pc == 8);
}

static void program(void) {
    /* Copy 16 bytes from RAM via SP DMA, double all eight signed lanes with
     * saturation and DMA back to a different address. Test a delay slot. */
    const uint32_t code[] = {
        0x24010020, 0x40810000, /* sp_mem_addr = 32 */
        0x24010100, 0x40810800, /* sp_dram_addr = 256 */
        0x2401000f, 0x40811000, /* sp_rd_len = 15 */
        0xc8012002,             /* lqv v1, 32(zero) */
        0x10000002,             /* skip over invalid opcode */
        0x4a010890,             /* vadd v2, v1, v1 */
        0xffffffff, 0xe8022003, /* sqv v2, 48(zero) */
        0x40811800,             /* sp_wr_len = 15, both addresses advanced */
        0x24014000, 0x40812000, /* set SIG2 */
        0x0000000d
    };
    const uint8_t in[] = {0x7f,0xff,0x80,0,0,1,0xff,0xff,0x40,0,0xc0,0,0x20,0,0,0};
    const uint8_t out[] = {0x7f,0xff,0x80,0,0,2,0xff,0xfe,0x7f,0xff,0x80,0,0x40,0,0,0};
    for (unsigned i = 0; i < sizeof code / 4; ++i) put(i * 4, code[i]);
    memcpy(ram + 256, in, 16);
    start();
    assert(n64_rsp_run(&s, &r, 40) == RSP_BREAK);
    assert(r.count == 14 && r.pc == 56 && (s.mi[2] & 1) && s.sp[4] == 0x243);
    assert(!memcmp(ram + 256, in, 16) && !memcmp(ram + 272, out, 16));
    assert(!ram[288]);
    assert(write_ai(0, 272) && write_ai(1, 16) && !memcmp(first, out, 8));
}

static void arithmetic(void) {
    /* VMULF with in-place broadcast. The first lane overwrites the source. */
    for (unsigned i = 0; i < 8; ++i) r.v[1][i] = 0x4000;
    r.v[2][0] = 0x4000;
    one(vu(0x00, 2, 1, 2, 8));
    for (unsigned i = 0; i < 8; ++i) assert(r.v[2][i] == 0x2000 && r.acc[i] == 0x20008000);
    r.v[1][0] = r.v[2][0] = 0x8000;
    one(vu(0x00, 3, 1, 2, 0));
    assert(r.v[3][0] == 0x7fff && r.acc[0] == 0x80008000);
    one(vu(0x08, 3, 1, 2, 0)); /* VMACF */
    assert(r.v[3][0] == 0x7fff && r.acc[0] == UINT64_C(0x100008000));
    for (unsigned i = 8; i <= 10; ++i) one(vu(0x1d, i, 0, 0, i));
    assert(r.v[8][0] == 1 && !r.v[9][0] && r.v[10][0] == 0x8000);
    r.v[1][0] = 0xffff; r.v[2][0] = 2;
    one(vu(0x04, 3, 1, 2, 0)); /* VMUDL */
    assert(r.v[3][0] == 1 && r.acc[0] == 1);
    one(vu(0x05, 3, 1, 2, 0)); /* VMUDM */
    assert(r.v[3][0] == 0xffff && r.acc[0] == UINT64_C(0xfffffffffffe));
    one(vu(0x06, 3, 1, 2, 0)); /* VMUDN */
    assert(r.v[3][0] == 0xfffe && r.acc[0] == 0x1fffe);
    one(vu(0x0f, 3, 1, 2, 0)); /* VMADH */
    assert(r.v[3][0] == 0xffff && r.acc[0] == UINT64_C(0xfffffffffffe));
    one(vu(0x0e, 3, 1, 2, 0)); /* VMADN */
    assert(r.v[3][0] == 0xfffc && r.acc[0] == 0x1fffc);
    one(vu(0x14, 3, 1, 2, 0)); /* VADDC, VADD */
    assert((r.vco & 1) && r.v[3][0] == 1);
    one(vu(0x10, 3, 1, 2, 0));
    assert(!r.vco && r.v[3][0] == 2);
    one(vu(0x15, 3, 2, 1, 0)); /* VSUBC feeds VGE */
    assert((r.vco & 0x101) == 0x101);
    one(vu(0x23, 3, 1, 1, 0));
    assert(!(r.vcc & 1) && r.v[3][0] == 0xffff && !r.vco);
    one(vu(0x23, 3, 1, 1, 0));
    assert(r.vcc & 1);
    one(vu(0x24, 3, 1, 2, 0)); /* VCL, unsigned upper bound */
    assert(r.v[3][0] == 2 && (r.vcc & 0x100));
    r.vco = r.vce = 1;
    r.v[1][0] = 1;
    one(vu(0x24, 3, 1, 2, 0));
    assert(r.v[3][0] == 0xfffe && !r.vce && !r.vco && (r.vcc & 1));
    r.v[1][0] = 0x8000;
    r.v[2][0] = 0x4000;
    one(vu(0x07, 3, 1, 2, 0)); /* VMUDH negative saturation */
    assert(r.v[3][0] == 0x8000 && r.acc[0] == UINT64_C(0xe00000000000));
    one(vu(0x0c, 3, 1, 2, 0)); /* VMADL saturates the low slice to zero */
    assert(!r.v[3][0] && r.acc[0] == UINT64_C(0xe00000002000));
    r.acc[0] = 0;
    one(vu(0x0d, 3, 1, 2, 0)); /* VMADM */
    assert(r.v[3][0] == 0xe000 && r.acc[0] == UINT64_C(0xffffe0000000));
    one(vu(0x11, 3, 1, 2, 0)); /* VSUB wraps ACC_LO but clamps VD */
    assert(r.v[3][0] == 0x8000 && r.acc[0] == UINT64_C(0xffffe0004000));
    for (unsigned i = 0; i < 8; ++i) {
        r.v[1][i] = 0;
        r.v[2][i] = (uint16_t)(i + 1);
    }
    one(vu(0x2a, 3, 1, 2, 3)); /* one element from each pair */
    one(vu(0x2c, 4, 1, 2, 6)); /* one element from each four-lane half */
    for (unsigned i = 0; i < 8; ++i) {
        assert(r.v[3][i] == (i & ~1u) + 2);
        assert(r.v[4][i] == (i & ~3u) + 3);
    }
}

static void transfers(void) {
    memset(s.sp_mem, 0, 4096);
    for (unsigned i = 0; i < 16; ++i) s.sp_mem[(4093 + i) & 4095] = (uint8_t)(i + 1);
    r.g[1] = 4093;
    one(0xc8242000); /* LQV first 3 bytes */
    one(0xc8242801); /* LRV remaining 13 */
    for (unsigned i = 0; i < 8; ++i) assert(r.v[4][i] == 0x0102 + 0x0202*i);
    one(0xe8042002); /* SQV */
    for (unsigned i = 0; i < 16; ++i) assert(s.sp_mem[32 + i] == i + 1);
    r.g[1] = 0x80ff;
    one(0x48812080); /* MTC2 byte index 1 */
    assert(r.v[4][0] == 0x0180 && r.v[4][1] == 0xff04);
    one(0x48022080); /* MFC2 sign extends */
    assert(r.g[2] == 0xffff80ff);
    r.g[1] = 4095;
    one(0xac220000); /* unaligned scalar store across DMEM wrap */
    one(0x8c230000);
    assert(r.g[3] == r.g[2]);
}

static void faults(void) {
    put(0, 0x08000000); put(4, 0); start();
    assert(n64_rsp_run(&s, &r, 100) == RSP_LIMIT && r.count == 100 && !(s.sp[4] & 3));
    put(0, 0xffffffff); start();
    assert(n64_rsp_run(&s, &r, 10) == RSP_OPCODE && r.pc == 0 && r.word == 0xffffffff);
    put(0, vu(0x03, 1, 2, 3, 0)); start();
    assert(n64_rsp_run(&s, &r, 1) == RSP_OPCODE);
    s.sp[1] = sizeof ram;
    put(0, 0x40801000); start(); /* out-of-range SP DMA */
    assert(n64_rsp_run(&s, &r, 1) == RSP_DEVICE);
    r.g[1] = 1;
    put(0, 0x40812000); start(); /* cannot recursively start a task */
    assert(n64_rsp_run(&s, &r, 1) == RSP_DEVICE);
}

int main(void) {
    assert(n64_start(&s, ram, sizeof ram, cart, sizeof cart, 0x80000400));
    fifo();
    program();
    arithmetic();
    transfers();
    faults();
    return 0;
}
