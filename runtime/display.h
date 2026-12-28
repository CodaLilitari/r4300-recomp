#ifndef R43_DISPLAY_H
#define R43_DISPLAY_H
#include "n64.h"

typedef struct { double x, y, inv_w, u, v, color[4]; } n64_vertex;

/* Fast3D-family display-list renderer for bring-up. No RSP instruction interpreter. */
typedef struct {
    uint32_t task, commands, lists, fills, rects, frames;
    uint32_t last_pc, bad_word, address, width, height;
    uint32_t primitive, combiner[2], mode;
    uint32_t segments[16], image, pitch, format, bits;
    uint32_t tile, tw, th, stride, size, left, top, palette, colors;
    uint32_t fill, clip[4], sync;
    double view[4], model[16], projection[16];
    n64_vertex vertices[32];
    uint32_t valid, textured, triangles;
    /* Cumulative diagnostics, never counted as rendered audio. */
    uint32_t audio_ignored;
} n64_display;

int n64_draw(n64 *, n64_display *);
int n64_ppm(const n64 *, const n64_display *, const char *);
#endif
