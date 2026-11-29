#pragma once
/* Tab5 keyboard (Ext.Port1, I2C 0x6D on G0/G1). Protocol notes: probes/kbd/KEYBOARD.md.
 * A poll task reads key events and turns them into LVGL keys (with the Aa and sym layers),
 * delivered through an LVGL keypad input device bound to the default group. */
#include <stdbool.h>
#include <stdint.h>
#include "t5_core/err.h"

typedef struct {
    uint8_t code;      /* row * 16 + column */
    bool down;
    uint32_t key;      /* LVGL key or Unicode code point after layers; 0 for modifiers */
    uint8_t mods;      /* T5KBD_MOD_* held when the event happened */
} t5kbd_event_t;

#define T5KBD_MOD_SHIFT 0x01   /* Aa */
#define T5KBD_MOD_SYM   0x02
#define T5KBD_MOD_CTRL  0x04
#define T5KBD_MOD_ALT   0x08

/* Returns true to claim the key (it then doesn't reach LVGL's keypad). */
typedef bool (*t5kbd_hook_t)(const t5kbd_event_t *ev, void *arg);

/* Powers the Ext.Port (EXT5V_EN), starts polling, and creates the LVGL keypad.
 * Call after t5_bsp_bringup() and t5_ui_init(). */
t5_err_t t5kbd_init(void);
bool t5kbd_present(void);
/* Called on the poll task for every event (logging, shortcuts). */
void t5kbd_set_hook(t5kbd_hook_t fn, void *arg);
void t5kbd_debug(void);   /* prints line levels and a test read (console "kbd") */
