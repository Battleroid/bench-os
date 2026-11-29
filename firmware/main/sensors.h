#pragma once
/* Sensor service: backpack bus (BMP390) and chip temperature into tsdb. */
void sensors_start(void);
void sensors_set_sea_level(float hpa);
#include "driver/i2c_master.h"
i2c_master_bus_handle_t sensors_i2c_bus(void);   /* the backpack bus, NULL before start */
