// Card Setup: the microSD card at a glance (its size, format, how full, how fast) and Initialize,
// which erases it and sets it up as FAT32 for Bench OS. That works for a used card and for one the
// Tab5 can't read: new, or formatted for another device (exFAT, NTFS). Initializing runs on a
// thread of its own (a big card takes a minute); it asks first, and refuses while something is
// using the card (plat_card_format).
#include <stdio.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/widgets.h"
#include "t5desk/wm.h"

static struct {
    wm_win_t *w;
    lv_obj_t *state, *hint, *v_name, *v_size, *v_fs, *v_used, *v_speed, *bar, *init, *eject;
    lv_timer_t *tick;
    bool busy;
    plat_card_t last;
} C;

static void size_text(char *b, size_t n, uint64_t bytes)
{
    if (bytes >= 1000000000ull) snprintf(b, n, "%.1f GB", bytes / 1e9);
    else snprintf(b, n, "%.0f MB", bytes / 1e6);
}
static void enable(lv_obj_t *o, bool on) { if (on) lv_obj_remove_state(o, LV_STATE_DISABLED); else lv_obj_add_state(o, LV_STATE_DISABLED); }
static void refresh(void)
{
    if (!C.w) return;
    plat_card_t c;
    plat_card_info(&c);
    C.last = c;
    char b[96], t[32];
    static const char *const STATE[] = {
        "There's no microSD card in the Tab5.",
        "The microSD card is ready.",
        "This card can't be read.",
        "The card is shared over USB-C.",
        "The card is ejected.",
    };
    static const char *const HINT[] = {
        "Put one in the slot on the Tab5's side.",
        "Initialize erases everything on it and sets it up again.",
        "It may be new, or set up for another device (exFAT or NTFS). Initialize it to use it here.",
        "Stop USB disk mode to see it here.",
        "Take it out, or put it back in to use it again.",
    };
    if (C.busy) {
        lv_label_set_text(C.state, "Initializing the card...");
        lv_label_set_text(C.hint, "Leave the card in. A big card can take a minute.");
    } else {
        lv_label_set_text(C.state, STATE[c.state]);
        lv_label_set_text(C.hint, HINT[c.state]);
    }
    bool ok = c.state == PLAT_CARD_OK;
    lv_label_set_text(C.v_name, ok && c.product[0] ? c.product : "--");
    if (ok) { size_text(t, sizeof t, (uint64_t)c.capacity_mb << 20); lv_label_set_text(C.v_size, t); } else lv_label_set_text(C.v_size, "--");
    if (ok && c.fs[0]) { snprintf(b, sizeof b, "%s, %u KB clusters", c.fs, (unsigned)(c.cluster / 1024)); lv_label_set_text(C.v_fs, b); }
    else lv_label_set_text(C.v_fs, c.state == PLAT_CARD_UNREADABLE ? "Not one the Tab5 reads" : "--");
    if (ok && c.total) {
        char u[24], tt[24];
        size_text(u, sizeof u, c.total - c.free);
        size_text(tt, sizeof tt, c.total);
        snprintf(b, sizeof b, "%s of %s", u, tt);
        lv_label_set_text(C.v_used, b);
        ui_progress_set(C.bar, (int)((c.total - c.free) * 100 / c.total));
    } else { lv_label_set_text(C.v_used, "--"); ui_progress_set(C.bar, 0); }
    if (ok && c.khz) { snprintf(b, sizeof b, "%.0f MHz, %d-bit", c.khz / 1000.0, c.bus_width); lv_label_set_text(C.v_speed, b); }
    else lv_label_set_text(C.v_speed, "--");
    enable(C.init, !C.busy && (ok || c.state == PLAT_CARD_UNREADABLE));
    enable(C.eject, !C.busy && ok);
}

/* ---- Initialize: ask, then erase on a thread --------------------------------------------------- */
static char s_err[160];
static bool s_ok;
static void done(void *arg)
{
    (void)arg;
    C.busy = false;
    static const char *const ok[] = { "OK" };
    if (s_ok) { plat_sound("click"); wm_alert_kind(WM_NOTE, "The card is ready.", "It's empty and set up for Bench OS (FAT32). Computers and cameras can read it too.", ok, 1, 0, NULL, NULL); }
    else wm_alert_kind(WM_STOP, "The card wasn't initialized.", s_err, ok, 1, 0, NULL, NULL);
    refresh();
}
static void worker(void *arg)
{
    (void)arg;
    s_ok = plat_card_format(s_err, sizeof s_err);
    plat_ui_async(done, NULL);
    plat_thread_exit();
}
static void confirmed(int b, void *arg)
{
    (void)arg;
    if (b != 1 || C.busy) return;
    C.busy = true;
    refresh();
    lv_refr_now(NULL);
    if (!plat_thread(worker, NULL, 6, "cardinit")) {
        C.busy = false;
        snprintf(s_err, sizeof s_err, "There isn't enough memory to start.");
        s_ok = false;
        done(NULL);
    }
}
static void on_init(lv_event_t *e)
{
    (void)e;
    char b[200];
    plat_card_t c = C.last;
    if (c.state == PLAT_CARD_OK && c.total) {
        char u[24];
        size_text(u, sizeof u, c.total - c.free);
        snprintf(b, sizeof b, "Everything on it will be erased: %s of files, including apps, maps, recordings and pictures. This can't be undone.", u);
    } else snprintf(b, sizeof b, "Whatever is on it will be erased, and it will be set up for Bench OS (FAT32). This can't be undone.");
    static const char *const btn[] = { "Cancel", "Initialize" };
    wm_alert_kind(WM_CAUTION, "Initialize the microSD card?", b, btn, 2, 0, confirmed, NULL);   /* Cancel is the default */
}
static void on_eject(lv_event_t *e)
{
    (void)e;
    static const char *const ok[] = { "OK" };
    if (!plat_volume_eject("/sd")) wm_alert_kind(WM_STOP, "The card can't be ejected now.", "Something may be using it: stop logging or sharing, and try again.", ok, 1, 0, NULL, NULL);
    refresh();
}
static void on_tick(lv_timer_t *t) { (void)t; if (wm_showing(C.w)) refresh(); }
static void closed(wm_win_t *w) { (void)w; if (C.tick) lv_timer_delete(C.tick); bool busy = C.busy; memset(&C, 0, sizeof C); C.busy = busy; }

static lv_obj_t *row(lv_obj_t *g, const char *label)
{
    lv_obj_t *slot = ui_labeled(g, label, 70);
    return ui_label(slot, "--", T5F_BODY, C_INK);
}
static void card_open(const char *arg)
{
    (void)arg;
    if (C.w) { wm_focus(C.w); return; }
    wm_win_cfg_t c = { .title = "Card Setup", .x = -1, .w = 380, .h = 320, .app_name = "Card Setup", .on_close = closed };
    C.w = wm_window(&c);
    lv_obj_t *b = wm_content(C.w);
    ui_flex(b, LV_FLEX_FLOW_COLUMN, 6, 10);
    lv_obj_t *top = lv_obj_create(b);
    lv_obj_remove_style_all(top);
    lv_obj_set_size(top, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(top, LV_FLEX_FLOW_ROW, 10, 0);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    wm_icon(top, "sd", 32);
    lv_obj_t *col = lv_obj_create(top);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, PT(300), LV_SIZE_CONTENT);
    ui_flex(col, LV_FLEX_FLOW_COLUMN, 2, 0);
    C.state = ui_label(col, "", T5F_UI, C_INK);
    C.hint = ui_label(col, "", T5F_META, C_INK2);
    lv_obj_set_width(C.hint, LV_PCT(100));                    /* wrapped before the window fits its height */
    lv_label_set_long_mode(C.hint, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *g = ui_group(b, "This card", false);
    C.v_name = row(g, "Name:");
    C.v_size = row(g, "Size:");
    C.v_fs = row(g, "Format:");
    C.v_used = row(g, "Used:");
    C.bar = ui_progress(g, 300);
    C.v_speed = row(g, "Speed:");
    lv_obj_t *r = lv_obj_create(b);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    ui_flex(r, LV_FLEX_FLOW_ROW, 8, 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    C.eject = ui_button(r, "Eject", false, on_eject, NULL);
    C.init = ui_button(r, "Initialize...", true, on_init, NULL);
    wm_help(C.init, "Initialize", "Erases the card and sets it up as FAT32: for a new card, one from another device, or a fresh start.");
    C.tick = lv_timer_create(on_tick, 1000, NULL);
    refresh();
    wm_fit_height(C.w);
}

static const app_t CARD = { "cardsetup", "Card Setup", "sd", card_open, APP_APPLICATION };
void app_cardsetup_register(void) { app_register(&CARD); }
