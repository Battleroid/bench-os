// Native apps from the microSD card (t5desk/benchapp.h): an ELF file loaded by Espressif's
// elf_loader into PSRAM and run in place. Names it imports resolve against the SDK table
// (bench_sdk_syms, made by tools/gen_sdk_syms.py). Loading, calling the entry and unloading all
// happen on the UI task; an app asks to go with bench_app_exit, and goes once its tasks have ended.
#include <stdio.h>
#include <string.h>
#include "esp_cache.h"
#include "esp_elf.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mmu_map.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "t5desk/benchapp.h"
#include "t5desk/plat.h"

static const char *TAG = "elfapp";

/* ---- executable memory -------------------------------------------------------------------------
 * IDF's memory protection marks the PSRAM heap read/write but not executable, which is worth
 * keeping. So an app's code gets pages from the heap as usual, and the MMU maps the same pages a
 * second time at a free address above the heap that no protection entry covers; the loader only
 * ever sees that second address. (esp_elf_malloc and esp_elf_free are wrapped at link time:
 * main/CMakeLists.txt.) */
void *__real_esp_elf_malloc(uint32_t n, bool exec);
void __real_esp_elf_free(void *ptr);
#define EXEC_MAPS 8
static struct { void *heap, *alias; size_t size; } s_exec[EXEC_MAPS];
void *__wrap_esp_elf_malloc(uint32_t n, bool exec)
{
    if (!exec) return __real_esp_elf_malloc(n, exec);
    const size_t page = CONFIG_MMU_PAGE_SIZE;
    size_t size = (n + page - 1) & ~(page - 1);
    int slot = -1;
    for (int i = 0; i < EXEC_MAPS && slot < 0; i++) if (!s_exec[i].alias) slot = i;
    if (slot < 0) return NULL;
    void *heap = heap_caps_aligned_alloc(page, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!heap) return NULL;
    /* two addresses, one memory: nothing may stay cached under the heap's address, or a later
     * write-back from there would land on the code */
    esp_cache_msync(heap, size, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
    esp_paddr_t pa;
    mmu_target_t target;
    void *alias = NULL;
    if (esp_mmu_vaddr_to_paddr(heap, &pa, &target) != ESP_OK ||
        /* (the caps only pick a region of addresses: on the P4 the PMP decides what's allowed, and it
         * has no entry up here, so the loader can still write the code through this address) */
        esp_mmu_map(pa, size, target, MMU_MEM_CAP_EXEC | MMU_MEM_CAP_READ | MMU_MEM_CAP_32BIT,
                    ESP_MMU_MMAP_FLAG_PADDR_SHARED, &alias) != ESP_OK) {
        ESP_LOGE(TAG, "no executable mapping for %u bytes", (unsigned)size);
        heap_caps_free(heap);
        return NULL;
    }
    s_exec[slot].heap = heap;
    s_exec[slot].alias = alias;
    s_exec[slot].size = size;
    return alias;
}
void __wrap_esp_elf_free(void *ptr)
{
    for (int i = 0; i < EXEC_MAPS; i++)
        if (ptr && s_exec[i].alias == ptr) {
            /* and nothing cached under the code's address once it's gone (a write-back to an
             * unmapped address is a PSRAM error) */
            esp_cache_msync(ptr, s_exec[i].size, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
            esp_cache_msync(ptr, s_exec[i].size, ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_INST);
            esp_mmu_unmap(ptr);
            heap_caps_free(s_exec[i].heap);
            memset(&s_exec[i], 0, sizeof s_exec[i]);
            return;
        }
    __real_esp_elf_free(ptr);
}

/* ---- loaded apps ------------------------------------------------------------------------------- */
extern const struct esp_elfsym bench_sdk_syms[];           /* sdk_syms.S */
#define APPS 4
typedef struct {
    bool used, leaving;
    char path[160];
    esp_elf_t elf;
    volatile int tasks;                                      /* bench_app_task ones still running */
    size_t psram;                                            /* what loading it took */
    uint32_t left_at;
} app_slot_t;
static app_slot_t s_app[APPS];
static lv_timer_t *s_reaper;

static app_slot_t *find(const char *path)
{
    for (int i = 0; path && i < APPS; i++) if (s_app[i].used && !strcmp(s_app[i].path, path)) return &s_app[i];
    return NULL;
}

/* the file, read as the loader asks: it only reads what it needs */
typedef struct { FILE *f; size_t size; char vbuf[4096]; } src_t;
static size_t src_size(void *ctx) { return ((src_t *)ctx)->size; }
static int src_read(void *ctx, size_t off, void *buf, size_t len)
{
    src_t *s = ctx;
    if (fseek(s->f, (long)off, SEEK_SET) != 0) return -5;
    return fread(buf, 1, len, s->f) == len ? 0 : -5;
}
static void src_close(void *ctx) { src_t *s = ctx; if (s->f) fclose(s->f); s->f = NULL; }

/* apps that asked to go, and whose tasks have ended: unloaded here, on the UI task */
static void reap(lv_timer_t *t)
{
    (void)t;
    bool any = false;
    for (int i = 0; i < APPS; i++) {
        app_slot_t *a = &s_app[i];
        if (!a->used || !a->leaving) { any |= a->used; continue; }
        if (a->tasks > 0 || plat_ms() - a->left_at < 300) { any = true; continue; }   /* a moment for the stack to unwind */
        esp_elf_deinit(&a->elf);
        ESP_LOGI(TAG, "%s unloaded (%u KB back)", a->path, (unsigned)(a->psram / 1024));
        memset(a, 0, sizeof *a);
    }
    if (!any && s_reaper) { lv_timer_delete(s_reaper); s_reaper = NULL; }
}

bool plat_app_run(const char *path, const char *arg, char *err, size_t n)
{
    static bool registered;
    if (!registered) { esp_elf_register_symbol(bench_sdk_syms); registered = true; }
    char *argv[3] = { NULL, (char *)arg, NULL };
    app_slot_t *a = find(path);
    if (a && a->leaving) { snprintf(err, n, "It's still closing. Try again in a moment."); return false; }
    if (a) { argv[0] = a->path; esp_elf_request(&a->elf, 0, arg ? 2 : 1, argv); return true; }   /* open again */
    for (int i = 0; i < APPS && !a; i++) if (!s_app[i].used) a = &s_app[i];
    if (!a) { snprintf(err, n, "Too many native apps are open. Quit one first."); return false; }
    src_t *s = heap_caps_calloc(1, sizeof *s, MALLOC_CAP_SPIRAM);
    if (!s) { snprintf(err, n, "There isn't enough memory."); return false; }
    char real[200];
    plat_path(path, real, sizeof real);
    s->f = fopen(real, "rb");
    if (!s->f) { heap_caps_free(s); snprintf(err, n, "Its file couldn't be opened."); return false; }
    setvbuf(s->f, s->vbuf, _IOFBF, sizeof s->vbuf);
    fseek(s->f, 0, SEEK_END);
    s->size = (size_t)ftell(s->f);
    memset(a, 0, sizeof *a);
    snprintf(a->path, sizeof a->path, "%s", path);
    size_t ps0 = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    elf_source_t src = { .size = src_size, .read = src_read, .close = src_close, .ctx = s };
    esp_elf_init(&a->elf);
    int64_t t0 = esp_timer_get_time();
    int e = esp_elf_relocate_source(&a->elf, &src);           /* closes the file */
    heap_caps_free(s);
    if (e) {
        esp_elf_deinit(&a->elf);
        memset(a, 0, sizeof *a);
        /* the console log names what's missing */
        snprintf(err, n, e == -88 ? "It needs something this version of Bench OS doesn't have (the console says what)."
                         : "It couldn't be loaded (error %d).", e);
        return false;
    }
    a->used = true;
    a->psram = ps0 - heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    ESP_LOGI(TAG, "%s loaded at 0x%08x: %u KB of PSRAM, %lld ms", path, (unsigned)esp_elf_runtime_base(&a->elf),
             (unsigned)(a->psram / 1024), (long long)(esp_timer_get_time() - t0) / 1000);   /* the base: crash address minus it = its place in NAME.elf.debug */
    argv[0] = a->path;
    esp_elf_request(&a->elf, 0, arg ? 2 : 1, argv);
    return true;
}
size_t plat_app_memory(const char *path) { app_slot_t *a = find(path); return a ? a->psram : 0; }
int elfapp_loaded(void) { int n = 0; for (int i = 0; i < APPS; i++) n += s_app[i].used; return n; }   /* Card Setup: none while it erases the card */

void bench_app_exit(const char *self)
{
    app_slot_t *a = find(self);
    if (!a || a->leaving) return;
    a->leaving = true;
    a->left_at = plat_ms();
    if (!s_reaper) s_reaper = lv_timer_create(reap, 100, NULL);
}

/* tasks through here end in Bench OS's code, so the app can be unloaded once they have */
typedef struct { app_slot_t *a; void (*fn)(void *); void *arg; } tramp_t;
static void trampoline(void *p)
{
    tramp_t t = *(tramp_t *)p;
    heap_caps_free(p);
    t.fn(t.arg);
    __atomic_fetch_sub(&t.a->tasks, 1, __ATOMIC_SEQ_CST);
    vTaskDeleteWithCaps(NULL);
}
bool bench_app_task(const char *self, void (*fn)(void *), void *arg, int stack_kb, int prio, int core, bool psram_stack)
{
    app_slot_t *a = find(self);
    if (!a || a->leaving) return false;
    tramp_t *t = heap_caps_malloc(sizeof *t, MALLOC_CAP_INTERNAL);
    if (!t) return false;
    *t = (tramp_t){ a, fn, arg };
    __atomic_fetch_add(&a->tasks, 1, __ATOMIC_SEQ_CST);
    uint32_t caps = psram_stack ? MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT : MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    if (xTaskCreatePinnedToCoreWithCaps(trampoline, "app", (uint32_t)stack_kb * 1024, t, (UBaseType_t)prio, NULL,
                                        core < 0 ? tskNO_AFFINITY : core, caps) != pdPASS) {
        __atomic_fetch_sub(&a->tasks, 1, __ATOMIC_SEQ_CST);
        heap_caps_free(t);
        return false;
    }
    return true;
}

/* errno for apps: theirs is the firmware's, as a loaded app has no thread-local storage (benchapp_compat.h) */
#include <errno.h>
int *bench_errno(void) { return &errno; }

/* elftest PATH [ARGS]: load an ELF, run its entry, unload it (the loader's own test) */
int elfapp_test(const char *path, int argc, char **argv)
{
    static bool registered;
    if (!registered) { esp_elf_register_symbol(bench_sdk_syms); registered = true; }
    size_t ps0 = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    src_t *s = heap_caps_calloc(1, sizeof *s, MALLOC_CAP_SPIRAM);
    if (!s) return -1;
    s->f = fopen(path, "rb");
    if (!s->f) { printf("ELFTEST can't open %s\n", path); heap_caps_free(s); return -1; }
    setvbuf(s->f, s->vbuf, _IOFBF, sizeof s->vbuf);
    fseek(s->f, 0, SEEK_END);
    s->size = (size_t)ftell(s->f);
    elf_source_t src = { .size = src_size, .read = src_read, .close = src_close, .ctx = s };
    esp_elf_t elf;
    esp_elf_init(&elf);
    int e = esp_elf_relocate_source(&elf, &src);
    heap_caps_free(s);
    printf("ELFTEST relocate=%d, psram used %u\n", e, (unsigned)(ps0 - heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
    if (e == 0) printf("ELFTEST request=%d\n", esp_elf_request(&elf, 0, argc, argv));
    esp_elf_deinit(&elf);
    printf("ELFTEST after unload: psram %d bytes vs before\n", (int)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) - (int)ps0);
    return e;
}
