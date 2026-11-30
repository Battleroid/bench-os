#pragma once
/* Native apps: an ELF file on the microSD card (/sd/apps/NAME/), loaded into PSRAM and run in
 * place, without rebuilding Bench OS. It can use the whole SDK: t5desk (wm.h, widgets.h, plat.h,
 * tsdb.h...), LVGL, the display plane and audio, plus libc, FreeRTOS and some of ESP-IDF
 * (firmware/main/sdk_exports.txt). Build one with bench_app_elf() in its component's CMakeLists.txt
 * (t5desk/project_include.cmake); its manifest.toml names the file:
 *
 *     name = "Doom"
 *     main = "doom.elf"
 *     sdk = 1              # BENCH_SDK below: Bench OS refuses an app built for another
 *     icon = "game"        # an icon name, or a PNG in the folder
 *
 * The app's life:
 *   - Opening it calls bench_app_main on the UI task: argv[0] is the app's path (its "self" for the
 *     calls below), argv[1] what to open (a file, or NULL). It makes its windows and returns.
 *     Opening it again while it's loaded calls bench_app_main again (focus the window, say).
 *   - Its windows, timers and event callbacks run its code as usual.
 *   - When it's done (its window closed, its tasks ended, its memory freed), it calls
 *     bench_app_exit(self). Bench OS unloads it a moment later, once the tasks it started with
 *     bench_app_task have ended. Nothing of it may run after that: no timer, callback or task.
 *   - Every launch after that is a fresh load: globals start over. */
#include <stdbool.h>

#define BENCH_SDK 1        /* bump when anything an app links against changes shape */

int bench_app_main(int argc, char **argv);    /* the app's entry (bench_app_elf makes it the ELF's) */
void bench_app_exit(const char *self);
/* a task Bench OS knows about: it ends when fn returns, and the app isn't unloaded before then */
bool bench_app_task(const char *self, void (*fn)(void *arg), void *arg, int stack_kb, int prio, int core, bool psram_stack);
