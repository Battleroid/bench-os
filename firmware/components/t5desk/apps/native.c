// Native apps on the microSD card (t5desk/benchapp.h): each /sd/apps folder whose manifest names an
// ELF file (main = "x.elf") becomes an ordinary app, in the Applications window and menu and on the
// desktop. Opening one checks it was built for this Bench OS, asks once whether to trust it (it
// runs with full access, unlike a Lua app), then loads and runs it (plat_app_run).
#include <stdio.h>
#include <string.h>
#include "t5desk/app.h"
#include "t5desk/benchapp.h"
#include "t5desk/lrt.h"
#include "t5desk/plat.h"
#include "t5desk/wm.h"

#define NATIVE_MAX 12
static PSRAM_BSS struct {
    app_t app;
    char id[48], name[48], icon[200], dir[160];
} s_nat[NATIVE_MAX];
static int s_n;
static PSRAM_BSS lpkg_t s_pk[16];

static size_t mem_of(int i)
{
    char path[220];
    lpkg_t p;
    if (!lrt_read_manifest(s_nat[i].dir, &p) || !p.elf[0]) return 0;
    snprintf(path, sizeof path, "%s/%s", s_nat[i].dir, p.elf);
    return plat_app_memory(path);
}
#define MEM(i) static size_t mem##i(void) { return mem_of(i); }
MEM(0) MEM(1) MEM(2) MEM(3) MEM(4) MEM(5) MEM(6) MEM(7) MEM(8) MEM(9) MEM(10) MEM(11)
static size_t (*const MEMS[NATIVE_MAX])(void) = { mem0, mem1, mem2, mem3, mem4, mem5, mem6, mem7, mem8, mem9, mem10, mem11 };

void native_scan(void)
{
    int n = lrt_packages(s_pk, 16);
    for (int i = 0; i < n; i++) {
        if (!s_pk[i].elf[0]) continue;
        int k = 0;
        while (k < s_n && strcmp(s_nat[k].dir, s_pk[i].dir)) k++;
        if (k == s_n) { if (s_n == NATIVE_MAX) continue; s_n++; }
        snprintf(s_nat[k].dir, sizeof s_nat[k].dir, "%s", s_pk[i].dir);
        snprintf(s_nat[k].id, sizeof s_nat[k].id, "native:%.40s", strrchr(s_pk[i].dir, '/') + 1);
        snprintf(s_nat[k].name, sizeof s_nat[k].name, "%s", s_pk[i].name);
        snprintf(s_nat[k].icon, sizeof s_nat[k].icon, "%s", s_pk[i].icon);
        s_nat[k].app = (app_t){ s_nat[k].id, s_nat[k].name, s_nat[k].icon, NULL, APP_APPLICATION, MEMS[k], s_nat[k].dir };
        app_register(&s_nat[k].app);
    }
}

/* ---- opening one ------------------------------------------------------------------------------ */
static lpkg_t s_pend;
static char s_pend_arg[200];
static bool s_pend_has_arg;
static void trust_key(const char *dir, char *key)
{
    uint32_t h = 2166136261u;
    for (const char *c = dir; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    sprintf(key, "na%08lx", (unsigned long)h);
}
static void run(const lpkg_t *p, const char *arg)
{
    static const char *const ok[] = { "OK" };
    char path[220], err[120], t[96];
    snprintf(path, sizeof path, "%s/%s", p->dir, p->elf);
    if (!plat_app_run(path, arg, err, sizeof err)) {
        snprintf(t, sizeof t, "\"%s\" couldn't open.", p->name);
        wm_alert_kind(WM_STOP, t, err, ok, 1, 0, NULL, NULL);
    }
}
static void trusted(int b, void *arg)
{
    (void)arg;
    if (b != 1) return;
    char key[16];
    trust_key(s_pend.dir, key);
    plat_setting_set(key, 1);
    run(&s_pend, s_pend_has_arg ? s_pend_arg : NULL);
}
void native_open(const char *dir, const char *arg)
{
    static const char *const ok[] = { "OK" };
    lpkg_t p;
    char t[96], b[200];
    if (!lrt_read_manifest(dir, &p) || !p.elf[0]) {
        wm_alert_kind(WM_STOP, "That app isn't on the card any more.", "Put the card back in, or reinstall the app in the card's apps folder.", ok, 1, 0, NULL, NULL);
        return;
    }
    if (p.sdk != BENCH_SDK) {                                /* built against another Bench OS: names may line up, shapes needn't */
        snprintf(t, sizeof t, "\"%s\" was built for a different Bench OS.", p.name);
        snprintf(b, sizeof b, "It's made for app SDK %d, and this Bench OS has SDK %d. Get a copy built for this version (BENCH_OS %s).",
                 p.sdk, BENCH_SDK, BENCH_VERSION);
        wm_alert_kind(WM_STOP, t, b, ok, 1, 0, NULL, NULL);
        return;
    }
    char key[16];
    trust_key(dir, key);
    if (plat_setting_get(key, 0)) { run(&p, arg); return; }
    s_pend = p;
    s_pend_has_arg = arg != NULL;
    snprintf(s_pend_arg, sizeof s_pend_arg, "%s", arg ? arg : "");
    snprintf(t, sizeof t, "Open \"%s\"?", p.name);
    static const char *const btn[] = { "Cancel", "Open" };
    wm_alert_kind(WM_CAUTION, t, "It's a native app: it runs with full access to the Tab5 (its files, the network, everything), "
                  "unlike a Lua app. Open it only if you trust where it came from. Bench OS asks once.", btn, 2, 1, trusted, NULL);
}
