#pragma once
// Sensor files: I2C sensors described in .toml files in /data/sensors/ (and /sd/sensors/), polled
// on a thread and published to tsdb. The format is at the top of sensorfile.c.
void sensorfile_start(void);    /* once, after the sensor bus is up */
int sensorfile_count(void);     /* the files that loaded */
