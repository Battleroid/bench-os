// A small streaming GIF89a writer: one global 256-colour palette, frames of palette indices,
// LZW-compressed (codes up to 12 bits, a clear code when the table fills), looping forever.
// Written from the GIF89a specification; frames go straight to the file as they come.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "t5desk/gif.h"
void *plat_realloc(void *p, size_t n);    /* plat.h's, without pulling in LVGL (PSRAM on the device) */

#define HASH 5003                     /* prime, a bit over 4096 entries */
struct gif {
    FILE *f;
    int w, h;
    /* LZW state for one frame */
    int32_t hkey[HASH];
    int16_t hcode[HASH];
    uint32_t acc;
    int nbits, code_size, next_code;
    uint8_t blk[256];
    int nblk;
    bool err;
};

static void put(gif_t *g, const void *p, size_t n) { if (fwrite(p, 1, n, g->f) != n) g->err = true; }
static void put16(gif_t *g, int v) { uint8_t b[2] = { (uint8_t)(v & 255), (uint8_t)(v >> 8) }; put(g, b, 2); }
static void flush_block(gif_t *g)
{
    if (!g->nblk) return;
    uint8_t n = (uint8_t)g->nblk;
    put(g, &n, 1);
    put(g, g->blk, (size_t)g->nblk);
    g->nblk = 0;
}
static void emit(gif_t *g, int code)
{
    g->acc |= (uint32_t)code << g->nbits;
    g->nbits += g->code_size;
    while (g->nbits >= 8) {
        g->blk[g->nblk++] = (uint8_t)(g->acc & 255);
        if (g->nblk == 255) flush_block(g);
        g->acc >>= 8;
        g->nbits -= 8;
    }
}

gif_t *gif_open(const char *real_path, int w, int h, const uint8_t rgb[256][3])
{
    gif_t *g = plat_realloc(NULL, sizeof *g);      /* ~30 KB: PSRAM */
    if (!g) return NULL;
    memset(g, 0, sizeof *g);
    g->f = fopen(real_path, "wb");
    if (!g->f) { plat_realloc(g, 0); return NULL; }
    g->w = w; g->h = h;
    put(g, "GIF89a", 6);
    put16(g, w); put16(g, h);
    uint8_t lsd[3] = { 0xF7, 0, 0 };              /* global table, 8 bits a colour, 256 entries */
    put(g, lsd, 3);
    put(g, rgb, 256 * 3);
    static const uint8_t loop[] = { 0x21, 0xFF, 11, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0', 3, 1, 0, 0, 0 };
    put(g, loop, sizeof loop);
    return g;
}

bool gif_frame(gif_t *g, const uint8_t *idx, int delay_cs)
{
    if (!g || g->err) return false;
    uint8_t gce[8] = { 0x21, 0xF9, 4, 0, (uint8_t)(delay_cs & 255), (uint8_t)(delay_cs >> 8), 0, 0 };
    put(g, gce, sizeof gce);
    uint8_t id[10] = { 0x2C, 0, 0, 0, 0, (uint8_t)(g->w & 255), (uint8_t)(g->w >> 8), (uint8_t)(g->h & 255), (uint8_t)(g->h >> 8), 0 };
    put(g, id, sizeof id);
    uint8_t min_size = 8;
    put(g, &min_size, 1);
    const int CLEAR = 256, END = 257;
    g->acc = 0; g->nbits = 0; g->nblk = 0;
    g->code_size = 9; g->next_code = 258;
    memset(g->hkey, 0xff, sizeof g->hkey);
    emit(g, CLEAR);
    int n = g->w * g->h;
    int prefix = idx[0];
    for (int i = 1; i < n; i++) {
        int c = idx[i];
        int32_t key = (int32_t)prefix << 8 | c;
        int hpos = (int)(((uint32_t)c << 4 ^ (uint32_t)prefix) % HASH);
        while (g->hkey[hpos] != -1 && g->hkey[hpos] != key) hpos = (hpos + 1) % HASH;
        if (g->hkey[hpos] == key) { prefix = g->hcode[hpos]; continue; }
        emit(g, prefix);
        if (g->next_code < 4096) {
            g->hkey[hpos] = key;
            g->hcode[hpos] = (int16_t)g->next_code;
            if (g->next_code == (1 << g->code_size) && g->code_size < 12) g->code_size++;
            g->next_code++;
        } else {                                   /* table full: start over */
            emit(g, CLEAR);
            g->code_size = 9; g->next_code = 258;
            memset(g->hkey, 0xff, sizeof g->hkey);
        }
        prefix = c;
    }
    emit(g, prefix);
    /* a clear before the end code: reading that last code can make the decoder widen its codes,
     * and after a clear both sides agree on 9 bits again */
    emit(g, CLEAR);
    g->code_size = 9;
    emit(g, END);
    if (g->nbits) { g->blk[g->nblk++] = (uint8_t)(g->acc & 255); if (g->nblk == 255) flush_block(g); }
    flush_block(g);
    uint8_t term = 0;
    put(g, &term, 1);
    return !g->err;
}

bool gif_close(gif_t *g)
{
    if (!g) return false;
    uint8_t trailer = 0x3B;
    put(g, &trailer, 1);
    bool ok = !g->err && fclose(g->f) == 0;
    plat_realloc(g, 0);
    return ok;
}
