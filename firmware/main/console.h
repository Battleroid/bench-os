#pragma once
/* Serial console: stats, shot, kbd, keys. */
#include "t5kbd.h"
void console_start(void);
void console_key_event(const t5kbd_event_t *ev);   /* logs keys when "keys" is on */
