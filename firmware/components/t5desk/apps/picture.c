// Picture Viewer: JPEG, PNG and BMP pictures, fitted to the window, with Previous and Next through the
// folder's pictures. Opens from Files (or shows the camera's DCIM folder when opened on its own).
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"
#if LV_USE_LODEPNG
#include "src/libs/lodepng/lodepng.h"
#endif

#define PICS 128
static PSRAM_BSS struct {
    wm_win_t *w;
    lv_obj_t *stage, *img, *info, *msg, *prev, *next, *catcher;
    uint16_t *full;                        /* the picture, RGB565 */
    int fw, fh;
    lv_draw_buf_t *fit;                    /* scaled to the stage */
    char dir[160], names[PICS][64];
    int n, cur;
} PV;

static bool pic_ext(const char *n)
{
    const char *d = strrchr(n, '.');
    return d && (!strcasecmp(d, ".jpg") || !strcasecmp(d, ".jpeg") || !strcasecmp(d, ".png") || !strcasecmp(d, ".bmp"));
}
static void load_dir(const char *dir)
{
    snprintf(PV.dir, sizeof PV.dir, "%s", dir);
    PV.n = 0;
    char real[220];
    plat_path(dir, real, sizeof real);
    DIR *d = opendir(real);
    struct dirent *de;
    while (d && (de = readdir(d)) && PV.n < PICS) if (de->d_name[0] != '.' && pic_ext(de->d_name)) snprintf(PV.names[PV.n++], sizeof PV.names[0], "%s", de->d_name);
    if (d) closedir(d);
    qsort(PV.names, PV.n, sizeof PV.names[0], (int (*)(const void *, const void *))strcasecmp);
}
/* fit the picture into the stage: a box filter when shrinking, nearest when growing */
static void refit(void)
{
    if (!PV.full) return;
    lv_obj_update_layout(PV.stage);
    int sw = lv_obj_get_content_width(PV.stage), sh = lv_obj_get_content_height(PV.stage);
    if (sw < 8 || sh < 8) return;
    double k = LV_MIN((double)sw / PV.fw, (double)sh / PV.fh);
    if (k > 2) k = 2;                                   /* small pictures: at most twice their size */
    int ow = LV_MAX(1, (int)(PV.fw * k)), oh = LV_MAX(1, (int)(PV.fh * k));
    if (PV.fit) { lv_image_set_src(PV.img, NULL); lv_draw_buf_destroy(PV.fit); }
    PV.fit = lv_draw_buf_create(ow, oh, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
    if (!PV.fit) return;
    for (int y = 0; y < oh; y++) {
        uint16_t *dst = (uint16_t *)(PV.fit->data + y * PV.fit->header.stride);
        int y0 = (int)(y / k), y1 = LV_MAX(y0 + 1, (int)((y + 1) / k));
        if (y1 > PV.fh) y1 = PV.fh;
        for (int x = 0; x < ow; x++) {
            int x0 = (int)(x / k), x1 = LV_MAX(x0 + 1, (int)((x + 1) / k));
            if (x1 > PV.fw) x1 = PV.fw;
            if (k >= 1) { dst[x] = PV.full[(size_t)y0 * PV.fw + x0]; continue; }
            uint32_t r = 0, g = 0, b = 0, c = 0;
            int step = LV_MAX(1, (x1 - x0) / 3);           /* sample, don't sum every pixel: fast enough */
            for (int yy = y0; yy < y1; yy += step)
                for (int xx = x0; xx < x1; xx += step) {
                    uint16_t p = PV.full[(size_t)yy * PV.fw + xx];
                    r += p >> 11; g += (p >> 5) & 63; b += p & 31; c++;
                }
            dst[x] = (uint16_t)((r / c) << 11 | (g / c) << 5 | (b / c));
        }
    }
    lv_image_set_src(PV.img, PV.fit);
    lv_obj_center(PV.img);
}
static bool decode(const char *path, char *err, size_t n)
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
    free(PV.full);
    PV.full = NULL;
    if (len > 3 && data[0] == 0xff && data[1] == 0xd8) {
        int w, h;
        ok = plat_jpeg_decode(data, (size_t)len, &PV.full, &w, &h);
        if (ok) { PV.fw = w; PV.fh = h; } else snprintf(err, n, "This JPEG can't be shown (it may be progressive, or too big).");
    }
#if LV_USE_LODEPNG
    else if (len > 8 && !memcmp(data, "\x89PNG", 4)) {
        unsigned char *out = NULL;
        unsigned w = 0, h = 0;
        unsigned e = lodepng_decode32(&out, &w, &h, data, (size_t)len);
        lv_draw_buf_t *db = (lv_draw_buf_t *)out;              /* LVGL's lodepng: an RGBA draw buffer */
        ok = !e && db && w && h && (uint64_t)w * h <= 3000u * 2000u;
        if (ok) {
            PV.full = malloc((size_t)w * h * 2);
            ok = PV.full != NULL;
            for (unsigned y = 0; ok && y < h; y++) {
                const uint8_t *s = db->data + y * db->header.stride;
                for (unsigned x = 0; x < w; x++, s += 4) {
                    unsigned a = s[3];                          /* over the dark stage */
                    unsigned r = s[0] * a / 255 + 0x1c * (255 - a) / 255, g = s[1] * a / 255 + 0x1c * (255 - a) / 255, b = s[2] * a / 255 + 0x22 * (255 - a) / 255;
                    PV.full[(size_t)y * w + x] = (uint16_t)((r & 0xf8) << 8 | (g & 0xfc) << 3 | b >> 3);
                }
            }
            PV.fw = (int)w; PV.fh = (int)h;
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
        if (ok) ok = (PV.full = malloc((size_t)w * h * 2)) != NULL;
        for (int y = 0; ok && y < h; y++) {
            const uint8_t *s = data + off + (size_t)(top_down ? y : h - 1 - y) * stride;
            for (int x = 0; x < w; x++, s += bpp / 8)
                PV.full[(size_t)y * w + x] = (uint16_t)((s[2] & 0xf8) << 8 | (s[1] & 0xfc) << 3 | s[0] >> 3);
        }
        if (ok) { PV.fw = w; PV.fh = h; } else snprintf(err, n, "This BMP can't be shown (only uncompressed 24- and 32-bit ones can).");
#undef LE32
    }
    else { ok = false; snprintf(err, n, "It isn't a JPEG, PNG or BMP picture."); }
    plat_realloc(data, 0);
    return ok;
}
static void show(int i)
{
    if (i < 0 || i >= PV.n) return;
    PV.cur = i;
    char path[240], err[96], b[160];
    snprintf(path, sizeof path, "%s/%s", PV.dir, PV.names[i]);
    lv_label_set_text(PV.msg, "Opening...");
    lv_obj_remove_flag(PV.msg, LV_OBJ_FLAG_HIDDEN);
    lv_refr_now(NULL);
    if (!decode(path, err, sizeof err)) {
        if (PV.fit) { lv_image_set_src(PV.img, NULL); lv_draw_buf_destroy(PV.fit); PV.fit = NULL; }
        lv_label_set_text(PV.msg, err);
        snprintf(b, sizeof b, "%s", PV.names[i]);
    } else {
        lv_obj_add_flag(PV.msg, LV_OBJ_FLAG_HIDDEN);
        refit();
        const char *d = strrchr(PV.names[i], '.');
        snprintf(b, sizeof b, "%s \xc2\xb7 %d x %d \xc2\xb7 %s \xc2\xb7 %d of %d", PV.names[i], PV.fw, PV.fh,
                 d && !strcasecmp(d, ".png") ? "PNG" : d && !strcasecmp(d, ".bmp") ? "BMP" : "JPEG", i + 1, PV.n);
    }
    lv_label_set_text(PV.info, b);
}
static void on_prev(lv_event_t *e) { (void)e; if (PV.n) show((PV.cur + PV.n - 1) % PV.n); }
static void on_next(lv_event_t *e) { (void)e; if (PV.n) show((PV.cur + 1) % PV.n); }
static void resized(wm_win_t *w, int cw, int ch) { (void)w; (void)cw; (void)ch; refit(); }
static void on_key(wm_win_t *w, uint32_t k, uint8_t mods) { (void)w; (void)mods; if (k == LV_KEY_LEFT) on_prev(NULL); else if (k == LV_KEY_RIGHT) on_next(NULL); }
static void on_plain_key(lv_event_t *e) { on_key(NULL, lv_event_get_key(e), 0); }      /* the arrows, without Ctrl */
static void focused(wm_win_t *w) { (void)w; ui_key_catcher_focus(PV.catcher); }
static void closed(wm_win_t *w)
{
    (void)w;
    if (PV.fit) lv_draw_buf_destroy(PV.fit);
    free(PV.full);
    memset(&PV, 0, sizeof PV);
}
static void picture_open(const char *arg)
{
    if (!PV.w) {
        wm_win_cfg_t c = { .title = "Picture Viewer", .x = -1, .w = 580, .h = 380, .resizable = true, .app_name = "Picture Viewer",
                           .on_close = closed, .on_resize = resized, .on_key = on_key, .on_focus = focused };
        PV.w = wm_window(&c);
        lv_obj_t *col = lv_obj_create(wm_content(PV.w));
        lv_obj_remove_style_all(col);
        lv_obj_set_size(col, LV_PCT(100), LV_PCT(100));
        ui_flex(col, LV_FLEX_FLOW_COLUMN, 6, 8);
        PV.stage = lv_obj_create(col);
        lv_obj_remove_style_all(PV.stage);
        lv_obj_set_width(PV.stage, LV_PCT(100));
        lv_obj_set_flex_grow(PV.stage, 1);
        lv_obj_set_style_bg_color(PV.stage, lv_color_hex(0x1c1c22), 0);
        lv_obj_set_style_bg_opa(PV.stage, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(PV.stage, lv_color_hex(C_INK), 0);
        lv_obj_set_style_border_width(PV.stage, ui_hair(), 0);
        lv_obj_remove_flag(PV.stage, LV_OBJ_FLAG_SCROLLABLE);
        PV.img = lv_image_create(PV.stage);
        PV.msg = ui_label(PV.stage, "", T5F_BODY, 0xd0d0d8);
        lv_obj_center(PV.msg);
        lv_obj_t *br = lv_obj_create(col);
        lv_obj_remove_style_all(br);
        lv_obj_set_size(br, LV_PCT(100), LV_SIZE_CONTENT);
        ui_flex(br, LV_FLEX_FLOW_ROW, 8, 0);
        lv_obj_set_flex_align(br, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        PV.prev = ui_button(br, "Previous", false, on_prev, NULL);
        PV.next = ui_button(br, "Next", false, on_next, NULL);
        PV.info = ui_label(br, "", T5F_META, C_INK2);
        lv_obj_set_flex_grow(PV.info, 1);
        lv_obj_set_width(PV.info, 1);
        lv_label_set_long_mode(PV.info, LV_LABEL_LONG_MODE_DOTS);
        PV.catcher = ui_key_catcher(col, on_plain_key, NULL);
    } else wm_focus(PV.w);
    char dir[160] = "/sd/DCIM", file[64] = "";
    if (arg && arg[0]) {
        snprintf(dir, sizeof dir, "%s", arg);
        char *sl = strrchr(dir, '/');
        if (sl) { snprintf(file, sizeof file, "%s", sl + 1); *sl = 0; }
    }
    load_dir(dir);
    if (PV.n > 1) { lv_obj_remove_state(PV.prev, LV_STATE_DISABLED); lv_obj_remove_state(PV.next, LV_STATE_DISABLED); }
    else { lv_obj_add_state(PV.prev, LV_STATE_DISABLED); lv_obj_add_state(PV.next, LV_STATE_DISABLED); }
    int at = 0;
    for (int i = 0; i < PV.n; i++) if (!strcmp(PV.names[i], file)) at = i;
    if (PV.n) show(at);
    else { lv_label_set_text(PV.msg, "No pictures in this folder."); lv_obj_remove_flag(PV.msg, LV_OBJ_FLAG_HIDDEN); }
}
static const app_t PICTURE = { "picture", "Picture Viewer", "picture", picture_open, APP_APPLICATION };
void app_picture_register(void) { app_register(&PICTURE); }
