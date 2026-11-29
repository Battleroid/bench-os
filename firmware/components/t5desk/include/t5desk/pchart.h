#pragma once
/* pchart: charts in the desktop's style B (gray beveled plot wells, Patchbay series colors,
 * yellow tooltip). A chart reads its data from tsdb channels and redraws itself; it fills
 * whatever size its parent gives it. */
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

typedef enum { PC_LINE, PC_BAR, PC_HIST, PC_GAUGE, PC_STAT, PC_TYPES } pc_type_t;
#define PC_MAX_SERIES 4

typedef struct {
    pc_type_t type;
    char ch[PC_MAX_SERIES][32];     /* tsdb channel ids; "" = unused */
    int ns;
    uint32_t window_s;              /* time window: 60, 600, 3600, 86400 ... */
    bool fixed_y;                   /* else auto-scale */
    float ymin, ymax;
    float warn, down;               /* gauge / stat thresholds (0 = none) */
} pc_cfg_t;

extern const char *const PC_TYPE_NAMES[PC_TYPES];
extern const uint32_t PC_SERIES_COLORS[PC_MAX_SERIES];

lv_obj_t *pchart_create(lv_obj_t *parent, const pc_cfg_t *cfg);
void pchart_set_cfg(lv_obj_t *chart, const pc_cfg_t *cfg);
const pc_cfg_t *pchart_cfg(lv_obj_t *chart);
/* All charts created with the same link group share one crosshair time. */
void pchart_link(lv_obj_t *chart, int group);
