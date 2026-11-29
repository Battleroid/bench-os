#pragma once
/* Sensor service: backpack bus (BMP390) and chip temperature into tsdb. */
void sensors_start(void);
void sensors_set_sea_level(float hpa);
