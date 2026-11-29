#pragma once
/* A streaming animated-GIF writer (GIF89a, one 256-colour palette, looping). */
#include <stdbool.h>
#include <stdint.h>

typedef struct gif gif_t;
gif_t *gif_open(const char *real_path, int w, int h, const uint8_t rgb[256][3]);
bool gif_frame(gif_t *g, const uint8_t *idx, int delay_cs);   /* w x h palette indices; delay in 1/100 s */
bool gif_close(gif_t *g);                                     /* writes the trailer; false if any write failed */
