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
