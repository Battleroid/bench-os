#pragma once
/* Lua runtime internals shared by the core (lrt.c), the ui module (lui.c) and the system
 * modules (lsys.c). */
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "lvgl.h"
#include "t5desk/lrt.h"
#include "t5desk/plat.h"

#define LQ_MAX 64
#define LT_MAX 32
#define LO_MAX 160
#define BUDGET_MS 3000

enum { EV_CALL, EV_EVAL, EV_WINCLOSED };
typedef struct {
    int kind;
    int ref;                     /* callback in the registry */
    int argt;                    /* 0 none, 1 number, 2 boolean, 3 string */
    double num;
    char *str;                   /* owned */
    int handle;
} lev_t;

typedef struct { int ref, id; uint32_t due, period; bool live; } ltimer_t;

struct lapp {
    lrt_cfg_t cfg;
    char name[48], dir[160], chunk[64], icon[200];
    char *source;
    lua_State *L;
    plat_sem_t *sem;
    lev_t q[LQ_MAX];
    int qh, qt;
    volatile bool stop, detached;
    size_t mem, mem_cap;
    uint32_t slice_ms;           /* when the current callback started (0 = not in one) */
    ltimer_t tm[LT_MAX];
    int next_timer;
    /* UI objects by handle (UI task only) */
    lv_obj_t *obj[LO_MAX];
    void *objdata[LO_MAX];
    volatile int nwin;
    volatile bool had_win;       /* once its last window closes, it ends */
    uint8_t uarts;               /* serial ports it has open (bit per port) */
    char err[200];
    lapp_t *next;
};

lapp_t *lrt_self(lua_State *L);
bool lrt_post(lapp_t *a, const lev_t *ev);    /* any task */
void lrt_slice_reset(lapp_t *a);              /* sleep and the like pause the budget */
void lrt_print(lapp_t *a, const char *text);
void lrt_need(lua_State *L, uint32_t perm, const char *what);   /* raises when not granted */

void lui_open(lua_State *L);
void lui_close_all(lapp_t *a);                /* UI task */
void lsys_open(lua_State *L);
void lsys_close_all(lapp_t *a);              /* its serial ports */
