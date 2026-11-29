#pragma once
/* Sensor service: backpack bus (BMP390) and chip temperature into tsdb. */
void sensors_start(void);
void sensors_set_sea_level(float hpa);
#include <stddef.h>
#include "driver/i2c_master.h"
i2c_master_bus_handle_t sensors_i2c_bus(void);   /* the backpack bus, NULL before start */
float sensors_pressure_hpa(void);                /* the BMP390's latest, 0 when there isn't one */
/* air.c */
void air_start(i2c_master_bus_handle_t bus);
int air_ens_validity(void);                      /* -1 absent, 0 normal, 1 warm-up, 2 initial start-up, 3 invalid */
void air_stats(char *buf, size_t n);
/* thermal.c */
void thermal_start(i2c_master_bus_handle_t bus);
void thermal_stats(char *buf, size_t n);
/* onboard.c: the Tab5's own IMU, battery and microphones */
void onboard_start(void);
