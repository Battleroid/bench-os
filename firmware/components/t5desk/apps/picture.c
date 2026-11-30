// Picture Viewer: JPEG, PNG and BMP pictures, fitted to the window, with Previous and Next through the
// folder's pictures. The app for pictures: Files and File > Open open them here; opened on its own,
// it asks which picture (the Open dialog).
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "t5desk/app.h"
#include "t5desk/picio.h"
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
    free(PV.full);
    PV.full = NULL;
    return picio_decode(path, &PV.full, &PV.fw, &PV.fh, err, n);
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
static void act_open(void *a);
static void on_key(wm_win_t *w, uint32_t k, uint8_t mods)
{
    (void)w;
    if (mods && (k == 'o' || k == 'O')) act_open(NULL);              /* Ctrl O */
    else if (k == LV_KEY_LEFT) on_prev(NULL);
    else if (k == LV_KEY_RIGHT) on_next(NULL);
}
static void on_plain_key(lv_event_t *e) { on_key(NULL, lv_event_get_key(e), 0); }      /* the arrows, without Ctrl */
static void focused(wm_win_t *w) { (void)w; ui_key_catcher_focus(PV.catcher); }
/* Picture menu: this picture on the desktop (Fill, unless another way was chosen before) */
static void act_desktop(void *a)
{
    (void)a;
    static const char *const ok[] = { "OK" };
    if (!PV.n || !PV.full) return;
    char path[240], err[96];
    snprintf(path, sizeof path, "%s/%s", PV.dir, PV.names[PV.cur]);
    int mode = 1;
    wm_desktop_picture(NULL, 0, &mode);
    if (!wm_set_desktop_picture(path, mode, err, sizeof err)) { wm_alert_kind(WM_STOP, "The picture can't be used.", err, ok, 1, 0, NULL, NULL); return; }
    plat_sound("click");
}
static void picture_open(const char *arg);
static const char *const PIC_EXTS[] = { "jpg", "jpeg", "png", "bmp", NULL };
static void chosen(const char *path, void *arg) { (void)arg; picture_open(path); }
static void act_open(void *a)
{
    (void)a;
    ui_open_dialog("Open a Picture", "Picture Viewer", PV.dir[0] ? PV.dir : "/sd/DCIM", PIC_EXTS, chosen, NULL);
}
static void act_close(void *a) { (void)a; if (PV.w) wm_close(PV.w); }
static const wm_item_t FILE_ITEMS[] = { { .label = "Open...", .shortcut = "Ctrl O", .fn = act_open }, { 0 },
                                        { .label = "Close Window", .shortcut = "Ctrl W", .fn = act_close } };
static const wm_item_t PIC_ITEMS[] = { { .label = "Set as Desktop Picture", .fn = act_desktop } };
static const wm_menu_t PIC_MENUS[] = { { "File", FILE_ITEMS, 3 }, { "Picture", PIC_ITEMS, 1 } };
static void on_open_btn(lv_event_t *e) { (void)e; act_open(NULL); }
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
                           .menus = PIC_MENUS, .menu_count = 2,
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
        ui_button(br, "Open...", false, on_open_btn, NULL);
        PV.prev = ui_button(br, "Previous", false, on_prev, NULL);
        PV.next = ui_button(br, "Next", false, on_next, NULL);
        PV.info = ui_label(br, "", T5F_META, C_INK2);
        lv_obj_set_flex_grow(PV.info, 1);
        lv_obj_set_width(PV.info, 1);
        lv_label_set_long_mode(PV.info, LV_LABEL_LONG_MODE_DOTS);
        PV.catcher = ui_key_catcher(col, on_plain_key, NULL);
    } else wm_focus(PV.w);
    if (!arg || !arg[0]) {                                  /* on its own: which picture? */
        if (!PV.n) {
            lv_label_set_text(PV.msg, "No picture is open.");
            lv_obj_remove_flag(PV.msg, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_state(PV.prev, LV_STATE_DISABLED);
            lv_obj_add_state(PV.next, LV_STATE_DISABLED);
            act_open(NULL);
        }
        return;
    }
    char dir[160], file[64] = "";
    snprintf(dir, sizeof dir, "%s", arg);
    char *sl = strrchr(dir, '/');
    if (sl) { snprintf(file, sizeof file, "%s", sl + 1); *sl = 0; }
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
