#pragma once
/* A picture file (JPEG, PNG or BMP, by its first bytes) to RGB565: *rgb is malloc'd (free() it),
 * w x h pixels. False, with a sentence in err, when it can't be read or shown. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
bool picio_decode(const char *path, uint16_t **rgb, int *w, int *h, char *err, size_t n);
