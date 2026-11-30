// Apps from the microSD card: an ELF file run in place from PSRAM by Espressif's elf_loader.
// (A first test: elfapp_test loads one, runs its entry and unloads it.)
#include <stdio.h>
#include <string.h>
#include "esp_elf.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "elfapp";

int bo_host_add(int a, int b) { return a + b; }
int bo_host_call(int (*fn)(int), int x) { return fn(x); }
/* the compiler's helpers (libgcc isn't built for position-independent code, so apps can't link
 * their own): doubles in software, 64-bit division, bit counting */
#define LIBGCC(X) X(__adddf3) X(__subdf3) X(__muldf3) X(__divdf3) X(__negdf2) X(__eqdf2) X(__nedf2) X(__ltdf2) X(__ledf2) \
    X(__gtdf2) X(__gedf2) X(__unorddf2) X(__fixdfsi) X(__fixunsdfsi) X(__floatsidf) X(__floatunsidf) X(__extendsfdf2) \
    X(__truncdfsf2) X(__fixdfdi) X(__fixunsdfdi) X(__floatdidf) X(__floatundidf) X(__fixsfdi) X(__fixunssfdi) X(__floatdisf) \
    X(__floatundisf) X(__divdi3) X(__udivdi3) X(__moddi3) X(__umoddi3) X(__ashldi3) X(__ashrdi3) X(__lshrdi3) X(__muldi3) \
    X(__clzsi2) X(__ctzsi2) X(__clzdi2) X(__ctzdi2) X(__popcountsi2) X(__bswapsi2) X(__bswapdi2)
#define DECL(n) extern void n(void);
LIBGCC(DECL)
#define SYM(n) ESP_ELFSYM_EXPORT(n),
static const struct esp_elfsym TEST_SYMS[] = {
    ESP_ELFSYM_EXPORT(bo_host_add),
    ESP_ELFSYM_EXPORT(bo_host_call),
    LIBGCC(SYM)
    ESP_ELFSYM_END
};

/* Executable memory. IDF's memory protection marks the PSRAM heap read/write but not executable,
 * which is worth keeping. So an app's code gets pages from the heap as usual, and the MMU maps the
 * same pages a second time, executable, at a free address above the heap that no protection entry
 * covers. The loader only ever sees the second address. (esp_elf_malloc and esp_elf_free are
 * wrapped at link time: main/CMakeLists.txt.) */
#include "esp_cache.h"
#include "esp_mmu_map.h"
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
    ESP_LOGI(TAG, "code: %u KB at %p (heap %p)", (unsigned)(size / 1024), alias, heap);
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

/* the file, read as the loader asks: it only reads what it needs */
typedef struct { FILE *f; size_t size; } src_t;
static size_t src_size(void *ctx) { return ((src_t *)ctx)->size; }
static int src_read(void *ctx, size_t off, void *buf, size_t len)
{
    src_t *s = ctx;
    if (fseek(s->f, (long)off, SEEK_SET) != 0) return -5;
    return fread(buf, 1, len, s->f) == len ? 0 : -5;
}
static void src_close(void *ctx) { src_t *s = ctx; if (s->f) fclose(s->f); s->f = NULL; }

int elfapp_test(const char *path, int argc, char **argv)
{
    static bool registered;
    if (!registered) { esp_elf_register_symbol(TEST_SYMS); registered = true; }
    size_t ps0 = heap_caps_get_free_size(MALLOC_CAP_SPIRAM), in0 = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    static src_t s;
    s.f = fopen(path, "rb");
    if (!s.f) { printf("ELFTEST can't open %s\n", path); return -1; }
    static char vbuf[4096];
    setvbuf(s.f, vbuf, _IOFBF, sizeof vbuf);
    fseek(s.f, 0, SEEK_END);
    s.size = (size_t)ftell(s.f);
    elf_source_t src = { .size = src_size, .read = src_read, .close = src_close, .ctx = &s };
    esp_elf_t elf;
    esp_elf_init(&elf);
    int64_t t0 = esp_timer_get_time();
    int e = esp_elf_relocate_source(&elf, &src);
    size_t in_min = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    printf("ELFTEST relocate=%d in %lld ms, size %u, psram used %u, internal used %u (min ever %u)\n", e,
           (long long)(esp_timer_get_time() - t0) / 1000, (unsigned)s.size,
           (unsigned)(ps0 - heap_caps_get_free_size(MALLOC_CAP_SPIRAM)), (unsigned)(in0 - heap_caps_get_free_size(MALLOC_CAP_INTERNAL)), (unsigned)in_min);
    if (e == 0) {
        int r = esp_elf_request(&elf, 0, argc, argv);
        printf("ELFTEST request=%d\n", r);
    }
    esp_elf_deinit(&elf);
    printf("ELFTEST after unload: psram %d, internal %d bytes vs before\n",
           (int)heap_caps_get_free_size(MALLOC_CAP_SPIRAM) - (int)ps0, (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL) - (int)in0);
    ESP_LOGI(TAG, "test done");
    return e;
}
