/* Hardware-facing tests built only from synthetic packets and memory. */
#include <assert.h>
#include <string.h>
#include "n64.h"
#include "display.h"

static n64 s;
static n64_display display;
static uint8_t ram[4194304], cart[0x101000];

static void wr(uint32_t physical, uint32_t word) {
    r43_store(&s.cpu, 0xa0000000u | physical, 4, word);
    assert(s.cpu.stop == R43_OK);
}

static void put(uint8_t *p, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (24 - 8 * i));
}

static void replace(r43 *c);
static void finish(r43 *c) { r43_tick(c, c->pc); c->g[1] = 7; }
static const r43_block b[] = {{0x80002000u, finish}};
static const r43_program next = {b, 1};
static void replace(r43 *c) { r43_tick(c, c->pc); c->overlay = &next; }

static void geometry(void) {
    /* Two columns of CI4 selected from a single packed byte per row. */
    const uint32_t cmds[] = {
        0xed000000, 0x00008008, 0xff100001, 0x00006000,
        0x03800010, 0x00002000, 0x01030040, 0x00002200, 0x01020040, 0x00002200,
        0xfd480000, 0x00002300, 0xf4000000, 0x07000004, 0xf5400200, 0,
        0xf2000000, 0x00004004, 0xfd100000, 0x00003000, 0xf0000000, 0x07008000,
        0xfa000000, 0xffffffff, 0xe4008008, 0, 0xb4000000, 0, 0xb3000000, 0x04000400,
        0x04000c2f, 0x00002400, 0xe9000000, 0, 0xb8000000, 0
    };
    put(ram + 0x2000, 0x00040004); put(ram + 0x2008, 0x00040004);
    for (int i = 0; i < 4; ++i) ram[0x2200 + 10*i + 1] = 1;
    ram[0x2300] = 0x12; ram[0x2301] = 0x21;
    ram[0x2403] = 1;
    ram[0x2413] = 255; ram[0x2412] = 255;
    put(ram + 0x3002, 0x07c1003f);
    for (unsigned i = 0; i < sizeof cmds / sizeof *cmds; ++i) put(ram + 0x4000 + i*4, cmds[i]);
    put(s.sp_mem + 0xff4, sizeof cmds);
    assert(n64_draw(&s, &display));
    assert(display.vertices[0].y == 0 && display.vertices[1].y == 2);
    assert(ram[0x6000] == 7 && ram[0x6001] == 0xc1 && ram[0x6003] == 0x3f);
    assert(ram[0x6005] == 0x3f && ram[0x6006] == 7);
}

int main(void) {
    put(cart, 0x80371240u);
    cart[0x1000] = 16;
    assert(!n64_start(&s, ram, 4096, cart, sizeof cart, 0x80000400));
    assert(n64_start(&s, ram, sizeof ram, cart, sizeof cart, 0x80000400));
    assert(ram[0x400] == 16 && s.cpu.ram_size == sizeof ram);
    assert(r43_load(&s.cpu, 0xb0000000u, 4) == 0x80371240u);
    r43_store(&s.cpu, 0xbfc007c0u, 8, UINT64_C(0x12345678abcdef01));
    assert(r43_load(&s.cpu, 0xbfc007c0u, 8) == UINT64_C(0x12345678abcdef01));
    wr(0x430000c, 0x200);
    assert(s.mi[3] == 16);
    wr(0x4600000, 0x2000);
    wr(0x4600004, 0x10001000);
    wr(0x460000c, 31);
    assert(s.pi_count == 1 && ram[0x2000] == 16 && (s.pi[4] & 1));
    s.cpu.cp0[R43_STATUS] = 0x401;
    s.cpu.steps = s.pi_end;
    n64_events(&s.cpu);
    assert(s.irq == 1 && s.cpu.pc == 0x80000180 && s.cpu.cp0[R43_EPC] == 0x80000400);
    wr(0x4600010, 2);
    assert(!(s.mi[2] & 16));
    r43_eret(&s.cpu);
    assert(s.cpu.pc == 0x80000400 && s.cpu.cp0[R43_STATUS] == 0x401);
    /* A four-byte controller reply with one end marker. */
    ram[0x1000] = 1; ram[0x1001] = 4; ram[0x1002] = 1; ram[0x1007] = 0xfe;
    s.joypad = 0x10007890;
    wr(0x4800000, 0x1000); wr(0x4800010, 0x1fc007c0);
    s.cpu.steps = s.si_end; n64_events(&s.cpu); wr(0x4800018, 0);
    wr(0x4800004, 0x1fc007c0);
    assert(ram[0x1003] == 0x10 && ram[0x1005] == 0x78 && ram[0x1006] == 0x90);
    /* Four pixels of RGBA5551 red in a 2x2 framebuffer. */
    uint32_t cmds[] = {
        0xed000000, 0x00008008, 0xff100001, 0x00006000, 0xf7000000, 0xf801f801,
        0xf6004004, 0, 0xe9000000, 0, 0xb8000000, 0
    };
    put(s.sp_mem + 0xfc0, 1);
    put(s.sp_mem + 0xff0, 0x4000);
    put(s.sp_mem + 0xff4, sizeof cmds);
    for (unsigned i = 0; i < sizeof cmds / sizeof *cmds; ++i) put(ram + 0x4000 + i*4, cmds[i]);
    assert(n64_draw(&s, &display));
    assert(display.frames == 1 && display.fills == 1 && ram[0x6000] == 0xf8 && ram[0x6007] == 1);
    put(ram + 0x4000, 0x77000000);
    assert(!n64_draw(&s, &display) && display.bad_word == 0x77000000);
    geometry();
    /* Dispatch must not return the function from the previously active bank. */
    r43_reset(&s.cpu, ram, sizeof ram, 0x80002000);
    const r43_block a[] = {{0x80002000, replace}};
    const r43_program first = {a, 1}, empty = {NULL, 0};
    s.cpu.overlay = &first;
    s.cpu.overlay_base = 0x80002000;
    s.cpu.overlay_end = 0x80002004;
    assert(r43_run(&s.cpu, &empty, 2) == R43_LIMIT && s.cpu.g[1] == 7);
    r43_reset(&s.cpu, ram, sizeof ram, 0);
    r43_store(&s.cpu, 0xa4600004, 4, 0x17fff000);
    r43_store(&s.cpu, 0xa460000c, 4, 0x1fff);
    assert(s.cpu.stop == R43_ADDRESS);
    return 0;
}
