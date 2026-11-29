/* Write a 3-frame GIF with the Bench OS encoder; tools check it decodes to the same indices. */
#include <stdio.h>
#include <stdlib.h>
#include "t5desk/gif.h"
void *plat_realloc(void *p, size_t n) { return n ? realloc(p, n) : (free(p), NULL); }
int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : "test.gif";
    static uint8_t pal[256][3], idx[160 * 120];
    for (int i = 0; i < 256; i++) { pal[i][0] = (uint8_t)i; pal[i][1] = (uint8_t)(255 - i); pal[i][2] = (uint8_t)(i * 7); }
    gif_t *g = gif_open(out, 160, 120, (const uint8_t (*)[3])pal);
    if (!g) return 1;
    for (int f = 0; f < 3; f++) {
        for (int y = 0; y < 120; y++) for (int x = 0; x < 160; x++) {
            int v = f == 2 ? (x * 37 + y * 101 + (x * y) % 13) & 255 : (x + y * 2 + f * 40) & 255;   /* frame 3: noisy, fills the table */
            idx[y * 160 + x] = (uint8_t)v;
        }
        if (!gif_frame(g, idx, 25)) return 2;
    }
    return gif_close(g) ? 0 : 3;
}
