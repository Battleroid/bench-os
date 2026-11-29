// SPDX-License-Identifier: Apache-2.0
// Stand-ins for tab5os services this OS does not use (yet): IMU auto-rotate,
// power states/suspend hooks, autosave. The lifted tab5os components call these.
#include "t5_imu/t5_imu.h"
#include "t5_power/power.h"
#include "t5_power/autosave.h"

t5_imu_status_t t5_imu_status(void) { return T5_IMU_FAILED; }
t5_err_t t5_imu_stream(uint32_t hz, t5_imu_cb_t cb, void *arg) { (void)hz; (void)cb; (void)arg; return T5_ERR_STATE; }
t5_power_state_t t5_power_state(void) { return T5_PWR_ACTIVE; }
t5_err_t t5_power_register_hook(const t5_suspend_hook_t *hook) { (void)hook; return T5_OK; }
void t5_power_user_activity(void) {}   /* no idle sleep yet (M8) */
/* No sleep states yet, so wake locks only need to be valid handles. */
struct t5_wakelock { int dummy; };
static struct t5_wakelock s_lock_token;
t5_wakelock_t *t5_wakelock_acquire_system(t5_lock_type_t type, const char *owner) { (void)type; (void)owner; return &s_lock_token; }
t5_wakelock_t *t5_wakelock_acquire(t5_lock_type_t type, const char *owner) { return t5_wakelock_acquire_system(type, owner); }
void t5_wakelock_release(t5_wakelock_t *lock) { (void)lock; }
t5_err_t t5_autosave_register(const char *name, t5_autosave_fn_t fn, void *arg) { (void)name; (void)fn; (void)arg; return T5_OK; }

/* ---- what t5_battery needs from the power service (Bench OS M8) ---------------------------- */
#include <stdio.h>
#include "esp_sleep.h"
#include "t5_bsp/xpin.h"
#include "t5_core/os.h"
#include "t5_pins/pins.h"
static bool s_low_power, s_usb_power;
static t5_shutdown_handler_t s_shutdown_fn;
static void *s_shutdown_arg;
static void (*s_off_notice)(t5_off_reason_t reason);
void t5_power_set_low_power(bool on) { s_low_power = on; }
bool t5_power_low_power(void) { return s_low_power; }
void t5_power_set_usb_power(bool present) { s_usb_power = present; }
void t5_power_set_shutdown_handler(t5_shutdown_handler_t fn, void *arg) { s_shutdown_fn = fn; s_shutdown_arg = arg; }
void t5_power_charge_sleep(uint32_t ms) { t5_delay_ms(ms); }
void t5_power_charge_mode_end(void) {}
t5_err_t t5_imu_read_temp(int32_t *centi_c) { (void)centi_c; return T5_ERR_STATE; }
const char *t5_off_reason_name(t5_off_reason_t r) { return r == T5_OFF_BATTERY_CRITICAL ? "battery critical" : r == T5_OFF_BATTERY ? "battery low" : "requested"; }
/* Bench OS sets this to say goodbye on screen first. */
void t5_compat_set_off_notice(void (*fn)(t5_off_reason_t reason)) { s_off_notice = fn; }
/* Cut the power the way tab5os does (M5Unified's sequence on the PWROFF_PULSE line). On USB
 * power the Tab5 keeps running: then this returns T5_ERR_STATE. */
t5_err_t t5_power_soft_off(t5_off_reason_t reason, bool emergency)
{
    (void)emergency;
    printf("POWER off: %s\n", t5_off_reason_name(reason));
    if (s_off_notice) s_off_notice(reason);
    t5_delay_ms(300);
    for (int i = 0; i < 10; i++) {
        t5_xpin_output(T5_XP_PWROFF_PULSE, (i & 1) == 0);
        t5_delay_ms(50);
    }
    t5_delay_ms(1000);
    t5_xpin_output(T5_XP_PWROFF_PULSE, false);
    return T5_ERR_STATE;                           /* still here: USB is powering it */
}
