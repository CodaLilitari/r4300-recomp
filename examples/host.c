#include <stdio.h>
#include "r43.h"

int main(void) {
    uint8_t ram[256] = {0};
    r43 cpu;
    r43_reset(&cpu, ram, sizeof ram, 0x80001000);
    r43_reason why = r43_run(&cpu, &r43_compiled, 100);
    printf("stop=%s pc=%08x result=%u\n", r43_reason_name(why), cpu.pc, (unsigned)cpu.g[2]);
    return !(why == R43_BREAK && cpu.pc == 0x80001010 && cpu.g[2] == 3);
}
