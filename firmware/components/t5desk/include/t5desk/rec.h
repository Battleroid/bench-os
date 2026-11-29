#pragma once
/* Data recorder: samples time-series channels at a fixed interval and writes CSV logs,
 * one file per session, e.g. /sd/logs/bench-2026-11-29-215400.csv. Runs on the UI task
 * (an LVGL timer); rows are buffered and written in batches so the card sees few writes.
 *
 * File format (spreadsheet-friendly):
 *   # Bench OS data log, started 2026-11-29 21:54:00, every 1000 ms
 *   time,elapsed_s,Temperature (°C),Pressure (hPa)
 *   2026-11-29 21:54:01,1.000,27.41,1018.72
 * A cell is empty when its channel has no sample newer than two intervals (sensor
 * unplugged). "time" is empty while the clock isn't set. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "t5desk/tsdb.h"

#define REC_MAX_CH 16

typedef struct {
    char ch[REC_MAX_CH][32];   /* tsdb channel ids; n = 0 means every channel */
    int n;
    uint32_t interval_ms;      /* 100 .. 3600000; 0 = 1000 */
    char dir[64];              /* device path; "" = /sd/logs */
} rec_cfg_t;

typedef struct {
    bool active;
    char path[128];            /* device path of the current (or last) log */
    uint32_t rows, interval_ms;
    int channels;
    uint64_t bytes;
    uint32_t started_ms;
    char error[64];            /* why the last session stopped early, or "" */
} rec_status_t;

/* UI task. False (and status.error set) when the folder or file can't be made. */
bool rec_start(const rec_cfg_t *cfg);
void rec_stop(void);
bool rec_active(void);
void rec_status(rec_status_t *out);
/* Called when the state changes (started, stopped, failed), on the UI task. Up to four. */
void rec_on_change(void (*fn)(void));
void rec_off_change(void (*fn)(void));
