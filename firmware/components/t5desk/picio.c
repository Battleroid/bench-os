// Picture files to RGB565: JPEG (the hardware decoder), PNG (LVGL's lodepng) and uncompressed
// 24- or 32-bit BMP. Shared by Picture Viewer and the desktop picture.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "t5desk/picio.h"
#include "t5desk/plat.h"
#if LV_USE_LODEPNG
#include "src/libs/lodepng/lodepng.h"
#endif

bool picio_decode(const char *path, uint16_t **rgb, int *ow, int *oh, char *err, size_t n)
{
    char real[220];
    plat_path(path, real, sizeof real);
    FILE *f = fopen(real, "rb");
    if (!f) { snprintf(err, n, "The file couldn't be opened."); return false; }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0 || len > 12 * 1024 * 1024) { fclose(f); snprintf(err, n, "The picture is too big to open."); return false; }
    uint8_t *data = plat_realloc(NULL, (size_t)len);
    bool ok = data && fread(data, 1, (size_t)len, f) == (size_t)len;
    fclose(f);
    if (!ok) { plat_realloc(data, 0); snprintf(err, n, "The file couldn't be read."); return false; }
    *rgb = NULL;
    uint16_t *full = NULL;
    int fw = 0, fh = 0;
    if (len > 3 && data[0] == 0xff && data[1] == 0xd8) {
        int w, h;
        ok = plat_jpeg_decode(data, (size_t)len, &full, &w, &h);
        if (ok) { fw = w; fh = h; } else snprintf(err, n, "This JPEG can't be shown (it may be progressive, or too big).");
    }
#if LV_USE_LODEPNG
    else if (len > 8 && !memcmp(data, "\x89PNG", 4)) {
        unsigned char *out = NULL;
        unsigned w = 0, h = 0;
        unsigned e = lodepng_decode32(&out, &w, &h, data, (size_t)len);
        lv_draw_buf_t *db = (lv_draw_buf_t *)out;              /* LVGL's lodepng: an RGBA draw buffer */
        ok = !e && db && w && h && (uint64_t)w * h <= 3000u * 2000u;
        if (ok) {
            full = malloc((size_t)w * h * 2);
            ok = full != NULL;
            for (unsigned y = 0; ok && y < h; y++) {
                const uint8_t *s = db->data + y * db->header.stride;
                for (unsigned x = 0; x < w; x++, s += 4) {
                    unsigned a = s[3];                          /* over the dark stage */
                    unsigned r = s[0] * a / 255 + 0x1c * (255 - a) / 255, g = s[1] * a / 255 + 0x1c * (255 - a) / 255, b = s[2] * a / 255 + 0x22 * (255 - a) / 255;
                    full[(size_t)y * w + x] = (uint16_t)((r & 0xf8) << 8 | (g & 0xfc) << 3 | b >> 3);
                }
            }
            fw = (int)w; fh = (int)h;
        }
        if (db) lv_draw_buf_destroy(db);
        if (!ok) snprintf(err, n, "This PNG can't be shown.");
    }
#endif
    else if (len > 54 && data[0] == 'B' && data[1] == 'M') {      /* uncompressed 24- or 32-bit BMP */
#define LE32(p) ((uint32_t)(p)[0] | (uint32_t)(p)[1] << 8 | (uint32_t)(p)[2] << 16 | (uint32_t)(p)[3] << 24)
        uint32_t off = LE32(data + 10), comp = LE32(data + 30);
        int32_t w = (int32_t)LE32(data + 18), h = (int32_t)LE32(data + 22);
        int bpp = data[28] | data[29] << 8;
        bool top_down = h < 0;
        if (top_down) h = -h;
        int stride = (int)(((int64_t)w * bpp / 8 + 3) & ~3);
        ok = (comp == 0 || (comp == 3 && bpp == 32)) && (bpp == 24 || bpp == 32) && w > 0 && h > 0 && (int64_t)w * h <= 3000 * 2000
             && off + (uint64_t)stride * h <= (uint64_t)len;
        if (ok) ok = (full = malloc((size_t)w * h * 2)) != NULL;
        for (int y = 0; ok && y < h; y++) {
            const uint8_t *s = data + off + (size_t)(top_down ? y : h - 1 - y) * stride;
            for (int x = 0; x < w; x++, s += bpp / 8)
                full[(size_t)y * w + x] = (uint16_t)((s[2] & 0xf8) << 8 | (s[1] & 0xfc) << 3 | s[0] >> 3);
        }
        if (ok) { fw = w; fh = h; } else snprintf(err, n, "This BMP can't be shown (only uncompressed 24- and 32-bit ones can).");
#undef LE32
    }
    else { ok = false; snprintf(err, n, "It isn't a JPEG, PNG or BMP picture."); }
    plat_realloc(data, 0);
    if (ok) { *rgb = full; *ow = fw; *oh = fh; } else free(full);
    return ok;
}
