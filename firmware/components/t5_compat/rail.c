// SPDX-License-Identifier: Apache-2.0
// Minimal switched-rail service (t5_power/rail.h from tab5os): reference counts per rail,
// driving the IO-expander enables. No sleep handling (this OS has no power states yet).
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "t5_bsp/xpin.h"
#include "t5_pins/pins.h"
#include "t5_power/rail.h"

struct t5_rail_hold { t5_rail_t rail; char owner[T5_RAIL_OWNER_LEN]; };

static int s_count[T5_RAIL_COUNT];
static SemaphoreHandle_t s_lock;

static t5_err_t drive(t5_rail_t r, bool on)
{
    switch (r) {
    case T5_RAIL_SPK: return t5_xpin_output(T5_XP_SPK_EN, on);
    case T5_RAIL_EXT5V: return t5_xpin_output(T5_XP_EXT5V_EN, on);
    case T5_RAIL_USB5V: return t5_xpin_output(T5_XP_USB5V_EN, on);
    case T5_RAIL_WLAN: return t5_xpin_output(T5_XP_WLAN_PWR_EN, on);
    default: return T5_OK;
    }
}

t5_err_t t5_rail_acquire_system(t5_rail_t rail, const char *owner, uint32_t flags, t5_rail_hold_t **out)
{
    (void)flags;
    if (rail >= T5_RAIL_COUNT || !out) return T5_ERR_INVALID_ARG;
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    t5_rail_hold_t *h = calloc(1, sizeof *h);
    if (!h) return T5_ERR_NO_MEM;
    h->rail = rail;
    strncpy(h->owner, owner ? owner : "?", sizeof h->owner - 1);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    t5_err_t e = s_count[rail]++ == 0 ? drive(rail, true) : T5_OK;
    xSemaphoreGive(s_lock);
    *out = h;
    return e;
}

t5_err_t t5_rail_acquire(t5_rail_t rail, const char *owner, uint32_t flags, t5_rail_hold_t **out)
{
    return t5_rail_acquire_system(rail, owner, flags, out);
}

t5_err_t t5_rail_release(t5_rail_hold_t *h)
{
    if (!h) return T5_ERR_INVALID_ARG;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    t5_err_t e = (s_count[h->rail] > 0 && --s_count[h->rail] == 0) ? drive(h->rail, false) : T5_OK;
    xSemaphoreGive(s_lock);
    free(h);
    return e;
}
