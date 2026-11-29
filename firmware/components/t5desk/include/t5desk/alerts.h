#pragma once
/* Alerts: a threshold above and/or below for any tsdb channel. When a reading crosses one the
 * desktop plays the alert sound (if asked) and says so; charts draw the thresholds. Saved in
 * /data/alerts.txt. A channel with an alert keeps its sensor running (tsdb_touch). */
#include <stdbool.h>

typedef struct {
    bool has_above, has_below, sound;
    float above, below;
} alert_t;

void alerts_init(void);                              /* loads them and starts the checker (UI task) */
bool alert_get(const char *channel_id, alert_t *out);   /* false: none set */
void alert_set(const char *channel_id, const alert_t *a);   /* NULL or nothing set clears it */
/* 1 above, -1 below, 0 inside (or no alert) */
int alert_state(const char *channel_id);
