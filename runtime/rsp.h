/* Synchronous signal processor for tasks loaded into the board's SP memories. */
#ifndef R43_RSP_H
#define R43_RSP_H
#include "n64.h"

typedef enum { RSP_BREAK, RSP_LIMIT, RSP_OPCODE, RSP_DEVICE } rsp_result;

typedef struct {
    uint32_t g[32];
    uint16_t v[32][8], vco, vcc;
    uint8_t vce;
    uint64_t acc[8]; /* low 48 bits of each lane */
    uint32_t pc, word, count;
} n64_rsp;

/* Zero-initialize once. Each call begins at SP_PC and preserves registers.
 * Returns RSP_BREAK only for an actual BREAK. The caller checks task flags. */
rsp_result n64_rsp_run(n64 *, n64_rsp *, uint32_t budget);
#endif
