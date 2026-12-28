/* A small native interpreter of graphics packets, using RDRAM as the render target.
 * Coordinates are U10.2, S10.5 texture starts and S5.10 derivatives.
 * This subset draws rectangles and textured or shaded triangles. */
#include "display.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint32_t be16(const uint8_t *p) { return p[0] << 8 | p[1]; }

static uint32_t address(const n64_display *d, uint32_t v) {
    return (v & 0xffffff) + d->segments[(v >> 24) & 15];
}

static uint8_t *at(n64 *s, uint32_t offset, uint32_t size) {
    return (uint64_t)offset + size > s->cpu.ram_size ? NULL : s->cpu.ram + offset;
}

static int pixel(n64 *s, const n64_display *d, unsigned x, unsigned y, uint32_t color) {
    if (x >= d->width || y >= d->height) return 0;
    uint8_t *p = at(s, d->address + 2 * (d->width * y + x), 2);
    if (!p) return 0;
    p[0] = (uint8_t)(color >> 8);
    p[1] = (uint8_t)color;
    return 1;
}

static int texture(n64 *s, const n64_display *d, unsigned x, unsigned y, uint32_t *color) {
    if (x >= d->tw || y >= d->th || !d->stride) return 0;
    uint8_t *p = at(s, d->tile + d->stride * y + (x * d->size >> 3), d->size == 16 ? 2 : 1);
    if (!p) return 0;
    if (d->size != 16) {
        unsigned index = *p;
        if (d->size == 4) index = (x & 1) ? index & 15 : index >> 4;
        if (index >= d->colors) return 0;
        p = at(s, d->palette + 2 * index, 2);
        if (!p) return 0;
    }
    *color = be16(p);
    return 1;
}

static int rectangle(n64 *s, n64_display *d, uint32_t a, uint32_t b, uint32_t st, uint32_t step) {
    unsigned fill = (a >> 24) == 0xf6;
    unsigned copy = !fill && ((d->mode >> 20) & 3) == 2;
    unsigned extra = fill || copy;
    unsigned x0 = (b >> 14) & 1023, y0 = (b >> 2) & 1023;
    unsigned x1 = ((a >> 14) & 1023) + extra, y1 = ((a >> 2) & 1023) + extra;
    int u = (int16_t)(st >> 16) * 32 - 1024 * (int)d->left;
    int v = (int16_t)st * 32 - 1024 * (int)d->top;
    int dx = (int16_t)(step >> 16) / (copy ? 4 : 1), dy = (int16_t)step;
    if (!d->width || !d->height) return 0;
    if (x1 > d->clip[2]) x1 = d->clip[2];
    if (y1 > d->clip[3]) y1 = d->clip[3];
    for (unsigned y = y0; y < y1; ++y) {
        if (y < d->clip[1]) continue;
        for (unsigned x = x0; x < x1; ++x) {
            if (x < d->clip[0]) continue;
            uint32_t color = d->fill >> (x & 1 ? 0 : 16);
            if (!fill) {
                int tx = (u + dx * (int)(x - x0)) / 1024;
                int ty = (v + dy * (int)(y - y0)) / 1024;
                if (!texture(s, d, (unsigned)tx, (unsigned)ty, &color)) return 0;
                if (!(color & 1)) continue;
                if (d->primitive != 0xffffffffu) {
                    unsigned r = ((color >> 11) & 31) * (d->primitive >> 24) / 255;
                    unsigned g = ((color >> 6) & 31) * (d->primitive >> 16 & 255) / 255;
                    unsigned blue = ((color >> 1) & 31) * (d->primitive >> 8 & 255) / 255;
                    color = (r << 11) | (g << 6) | (blue << 1) | 1;
                }
            }
            if (!pixel(s, d, x, y, color)) return 0;
        }
    }
    if (fill) ++d->fills;
    else ++d->rects;
    return 1;
}

static void transform(const double *m, const double *v, double *out) {
    for (int i = 0; i < 4; ++i)
        out[i] = m[i] * v[0] + m[i + 4] * v[1] + m[i + 8] * v[2] + m[i + 12] * v[3];
}

static int matrix(n64 *s, n64_display *d, uint32_t a, uint32_t b) {
    unsigned flags = (a >> 16) & 255;
    uint8_t *p = at(s, address(d, b), 64);
    if (!p || (flags & 4)) return 0;
    double values[16], product[16];
    double *m = flags & 1 ? d->projection : d->model;
    for (int i = 0; i < 16; ++i)
        values[i] = (int16_t)be16(p + 2 * i) + be16(p + 32 + 2 * i) / 65536.0;
    if (flags & 2) memcpy(m, values, sizeof values);
    else {
        for (int i = 0; i < 16; i += 4) transform(m, values + i, product + i);
        memcpy(m, product, sizeof product);
    }
    return 1;
}

static int vertices(n64 *s, n64_display *d, uint32_t a, uint32_t b) {
    unsigned first = (a >> 17) & 127, n = (a >> 10) & 63;
    uint8_t *p = at(s, address(d, b), 16 * n);
    if (!p || !n || first + n > 32 || (a & 1023) + 1 != 16 * n) return 0;
    for (unsigned i = first; i < first + n; ++i, p += 16) {
        double xyz[4] = {(int16_t)be16(p), (int16_t)be16(p + 2), (int16_t)be16(p + 4), 1};
        double eye[4], clip[4];
        transform(d->model, xyz, eye);
        transform(d->projection, eye, clip);
        n64_vertex *v = &d->vertices[i];
        v->inv_w = clip[3] > 0.0001 ? 1.0 / clip[3] : 0.0;
        v->x = d->view[2] + clip[0] * v->inv_w * d->view[0];
        v->y = d->view[3] - clip[1] * v->inv_w * d->view[1];
        v->u = (int16_t)be16(p + 8) / 32.0;
        v->v = (int16_t)be16(p + 10) / 32.0;
        for (int j = 0; j < 4; ++j) v->color[j] = p[12 + j];
        d->valid |= 1u << i;
    }
    return 1;
}

static double edge(const n64_vertex *a, const n64_vertex *b, double x, double y) {
    return (b->x - a->x) * (y - a->y) - (b->y - a->y) * (x - a->x);
}

static unsigned clip_coord(double v, unsigned lo, unsigned hi) {
    return v <= lo ? lo : v >= hi ? hi : (unsigned)v;
}

static int triangle(n64 *s, n64_display *d, uint32_t indices) {
    unsigned ia = indices >> 17 & 127, ib = indices >> 9 & 127, ic = indices >> 1 & 127;
    if (ia >= 32 || ib >= 32 || ic >= 32) return 0;
    uint32_t use = (1u << ia) | (1u << ib) | (1u << ic);
    if ((d->valid & use) != use) return 0;
    const n64_vertex *a = &d->vertices[ia], *b = &d->vertices[ib], *c = &d->vertices[ic];
    ++d->triangles;
    double area = edge(a, b, c->x, c->y);
    if (!area || !a->inv_w || !b->inv_w || !c->inv_w) return 1;
    unsigned left = clip_coord(fmin(a->x, fmin(b->x, c->x)), d->clip[0], d->clip[2]);
    unsigned top = clip_coord(fmin(a->y, fmin(b->y, c->y)), d->clip[1], d->clip[3]);
    unsigned right = clip_coord(ceil(fmax(a->x, fmax(b->x, c->x))), d->clip[0], d->clip[2]);
    unsigned bottom = clip_coord(ceil(fmax(a->y, fmax(b->y, c->y))), d->clip[1], d->clip[3]);
    for (unsigned y = top; y < bottom; ++y) for (unsigned x = left; x < right; ++x) {
        double i = edge(b, c, x + 0.5, y + 0.5) / area;
        double j = edge(c, a, x + 0.5, y + 0.5) / area;
        double k = 1 - i - j;
        if (i < -1e-7 || j < -1e-7 || k < -1e-7) continue;
        uint32_t color = 1;
        if (d->textured) {
            if (!d->tw || !d->th) return 0;
            double z = i * a->inv_w + j * b->inv_w + k * c->inv_w;
            if (z <= 0) continue;
            double u = (i * a->inv_w * a->u + j * b->inv_w * b->u + k * c->inv_w * c->u) / z;
            double v = (i * a->inv_w * a->v + j * b->inv_w * b->v + k * c->inv_w * c->v) / z;
            unsigned tx = clip_coord(u - d->left, 0, d->tw - 1);
            unsigned ty = clip_coord(v - d->top, 0, d->th - 1);
            if (!texture(s, d, tx, ty, &color)) return 0;
            if (!(color & 1)) continue;
            if (((d->combiner[0] >> 15) & 31) == 4) { /* texture times vertex shade */
                uint32_t shaded = 1;
                for (int m = 0; m < 3; ++m) {
                    unsigned shift = 11 - m * 5;
                    double light = i * a->color[m] + j * b->color[m] + k * c->color[m];
                    double channel = (color >> shift & 31) * light / 255.0;
                    shaded |= clip_coord(channel + 0.5, 0, 31) << shift;
                }
                color = shaded;
            }
        } else {
            for (int m = 0; m < 3; ++m) {
                double channel = i * a->color[m] + j * b->color[m] + k * c->color[m];
                color |= (clip_coord(channel, 0, 255) >> 3) << (11 - m * 5);
            }
        }
        if (!pixel(s, d, x, y, color)) return 0;
    }
    return 1;
}

static int draw_list(n64 *s, n64_display *d, uint32_t start, uint32_t end,
                     unsigned depth, unsigned *budget) {
    if (depth > 12 || start & 7) return 0;
    ++d->lists;
    for (uint32_t pc = start; pc + 8 <= end && *budget; pc += 8) {
        --*budget;
        uint8_t *p = at(s, pc, 8);
        if (!p) return 0;
        uint32_t a = be32(p), b = be32(p + 4);
        d->last_pc = pc; d->bad_word = a;
        ++d->commands;
        switch (a >> 24) {
        case 0x00: case 0xb6: case 0xb7: case 0xb9:
        case 0xe6: case 0xe7: case 0xe8: case 0xf8: case 0xf9: case 0xfb:
            break;
        case 0x01:
            if (!matrix(s, d, a, b)) return 0;
            break;
        case 0x03: {
            uint8_t *v = at(s, address(d, b), 16);
            if (!v || ((a >> 16) & 255) != 0x80) return 0;
            for (int i = 0; i < 4; ++i)
                d->view[i] = (int16_t)be16(v + (i / 2) * 8 + (i % 2) * 2) / 4.0;
            break;
        }
        case 0x04:
            if (!vertices(s, d, a, b)) return 0;
            break;
        case 0xbb: d->textured = a & 1; break;
        case 0xb1:
            if (!triangle(s, d, a) || !triangle(s, d, b)) return 0;
            break;
        case 0xbf:
            if (!triangle(s, d, b)) return 0;
            break;
        case 0xbc:
            if ((a & 255) == 6) d->segments[(a >> 10) & 15] = b & 0xffffff;
            break;
        case 0x06:
            if (!draw_list(s, d, address(d, b), (uint32_t)s->cpu.ram_size, depth + 1, budget)) return 0;
            if (a & 0x10000) return 1;
            break;
        case 0xb8: return 1;
        case 0xba: {
            unsigned bits = a & 255, shift = (a >> 8) & 255;
            if (bits >= 32 || shift + bits > 32) return 0;
            uint32_t mask = ((1u << bits) - 1u) << shift;
            d->mode = (d->mode & ~mask) | (b & mask);
            break;
        }
        case 0xe9: d->sync = 1; break;
        case 0xed:
            d->clip[0] = a >> 14 & 1023; d->clip[1] = a >> 2 & 1023;
            d->clip[2] = b >> 14 & 1023; d->clip[3] = b >> 2 & 1023;
            break;
        case 0xff:
            if ((a >> 19 & 31) != 2) return 0;
            d->address = address(d, b); d->width = (a & 0xfff) + 1;
            d->height = d->clip[3];
            break;
        case 0xfd:
            d->format = (a >> 21) & 7; d->bits = 4u << ((a >> 19) & 3);
            d->image = address(d, b); d->pitch = (a & 4095) + 1;
            break;
        case 0xf0:
            d->palette = d->image; d->colors = ((b >> 14) & 1023) + 1;
            if (!at(s, d->palette, 2 * d->colors)) return 0;
            break;
        case 0xf2:
            d->left = a >> 14 & 1023; d->top = a >> 2 & 1023;
            d->tw = (b >> 14 & 1023) - d->left + 1;
            d->th = (b >> 2 & 1023) - d->top + 1;
            if (d->tw > 1024 || d->th > 1024) return 0;
            break;
        case 0xf4:
            if (!(d->format == 2 && d->bits == 8) && !(d->format == 0 && d->bits == 16)) return 0;
            d->size = d->bits;
            d->stride = d->pitch * (d->bits / 8);
            d->tile = d->image + d->stride * (a >> 2 & 1023) + (d->bits / 8) * (a >> 14 & 1023);
            break;
        case 0xf5:
            /* Loading packed CI4 as bytes is common. Use the render tile's
             * pixel width, while preserving the source image's byte pitch. */
            if ((b >> 24 & 7) == 0) {
                d->size = 4u << (a >> 19 & 3);
                if (d->size == 32 || (b >> 20 & 15)) return 0;
            }
            break;
        case 0xf7: d->fill = b; break;
        case 0xfa: d->primitive = b; break;
        case 0xfc: d->combiner[0] = a; d->combiner[1] = b; break;
        case 0xf6:
            if (!rectangle(s, d, a, b, 0, 0)) return 0;
            break;
        case 0xe4:
            if (pc + 24 > end || !at(s, pc, 24) || p[8] != 0xb4 || p[16] != 0xb3) return 0;
            if (!rectangle(s, d, a, b, be32(p + 12), be32(p + 20))) return 0;
            pc += 16;
            break;
        default: return 0;
        }
    }
    return 0;
}

int n64_draw(n64 *s, n64_display *d) {
    const uint8_t *desc = s->sp_mem + 0xfc0;
    uint32_t pc = be32(desc + 48) & 0x1fffffff;
    uint32_t bytes = be32(desc + 52);
    d->task = be32(desc);
    if (d->task != 1 || !bytes || (bytes & 7) || !at(s, pc, bytes)) return 0;
    memset(d->segments, 0, sizeof d->segments);
    d->valid = 0;
    d->sync = 0;
    unsigned budget = 65536;
    if (!draw_list(s, d, pc, pc + bytes, 0, &budget) || !d->sync) return 0;
    ++d->frames;
    d->bad_word = 0;
    return 1;
}

int n64_ppm(const n64 *s, const n64_display *d, const char *name) {
    if (!d->frames || !d->width || !d->height ||
        (uint64_t)d->address + 2u * d->width * d->height > s->cpu.ram_size) return 0;
    FILE *f = fopen(name, "wb");
    if (!f) return 0;
    fprintf(f, "P6\n%u %u\n255\n", d->width, d->height);
    for (unsigned i = 0; i < d->width * d->height; ++i) {
        uint32_t color = be16(s->cpu.ram + d->address + i * 2);
        for (int shift = 11; shift > 0; shift -= 5) {
            unsigned v = (color >> shift) & 31;
            fputc((int)((v << 3) | (v >> 2)), f);
        }
    }
    int good = !ferror(f);
    return fclose(f) == 0 && good;
}
