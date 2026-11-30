#pragma once
/* Time-series store: every sensor channel keeps recent raw samples plus min/max/average
 * buckets at 10 s and 60 s, so a chart can draw the last minute or the last day quickly.
 * Writers (sensor tasks) and readers (charts on the UI task) may run concurrently. */
#include <stdbool.h>
#include <stdint.h>

#define TSDB_MAX_CH 64   /* each ~70 KB of PSRAM, only once created: room for your own sensors */

typedef struct {
    char id[32];        /* "bmp390.temp" */
    char name[32];      /* "Temperature" */
    char unit[12];      /* "\xc2\xb0""C" */
    char source[24];    /* "BMP390 @ 0x77" */
    uint8_t decimals;   /* display precision */
    bool live;          /* sensor currently answering */
} tsdb_info_t;

typedef struct {
    uint32_t t;         /* ms since boot, bucket start for aggregates */
    float min, max, avg;
} tsdb_pt_t;

/* Returns the channel index (existing one when id matches), or -1 when full. */
int tsdb_channel(const char *id, const char *name, const char *unit, const char *source, int decimals);
int tsdb_find(const char *id);
void tsdb_set_live(int ch, bool live);
/* Demand: charts on screen and the recorder touch the channels they use, so a costly sensor
 * (the thermal camera) can rest while nobody is looking. tsdb_seen: ms of the last touch, 0 never. */
void tsdb_touch(int ch);
uint32_t tsdb_seen(int ch);
void tsdb_push(int ch, uint32_t t_ms, float v);
int tsdb_count(void);
bool tsdb_info(int ch, tsdb_info_t *out);
bool tsdb_last(int ch, float *v, uint32_t *t_ms);
/* Points covering [from, to] ms, at most max of them: raw samples when they fit, otherwise
 * buckets (min/max kept, so peaks survive downsampling). Returns the count written. */
int tsdb_query(int ch, uint32_t from_ms, uint32_t to_ms, int max, tsdb_pt_t *out);
/* min / max / average of the raw window [from, to]. False when no samples. */
bool tsdb_stats(int ch, uint32_t from_ms, uint32_t to_ms, float *mn, float *mx, float *avg);

/* Temperature units (Control Panels > Date, Time & Units): channels in "°C" are stored in Celsius
 * and read back (tsdb_info, tsdb_last, tsdb_query, tsdb_stats) in the unit chosen, so every
 * chart, list, log and alert follows it. Writers always push Celsius. tsdb_temp converts a
 * Celsius value of an app's own (the thermal camera's) the same way. */
void tsdb_set_fahrenheit(bool on);
bool tsdb_fahrenheit(void);
bool tsdb_is_temp(int ch);          /* stored in Celsius, whatever it's shown in */
float tsdb_temp(float celsius);
const char *tsdb_temp_unit(void);   /* "°C" or "°F" */
