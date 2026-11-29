#pragma once
/* What the desktop needs from the platform. Implemented by firmware/main/plat_esp.c on the
 * device and sim/plat_sim.c in the PC simulator. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void plat_sound(const char *event);                 /* "click", "open", "close", "collapse", "alert", "trash", ... */
int plat_setting_get(const char *key, int def);     /* persisted ints (keys <= 15 chars) */
void plat_setting_set(const char *key, int value);
void plat_time_text(char *buf, size_t n);           /* "9:54 PM", or "--:--" when the clock isn't set */
uint32_t plat_ms(void);
void plat_set_brightness(int percent);
void plat_set_volume(int percent);
/* Volumes for Files and the control strip: mount path, label, sizes in bytes. */
typedef struct { const char *path, *label, *icon; bool removable; } plat_volume_t;
int plat_volumes(const plat_volume_t **out);
bool plat_volume_space(const char *path, uint64_t *total, uint64_t *free_bytes);
void plat_restart(void);
/* Run fn on the UI task later (from any task). */
void plat_ui_async(void (*fn)(void *), void *arg);
