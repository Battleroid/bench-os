#pragma once
/* A very small protobuf reader and writer: just the wire format (varint, 32-bit, length-
 * delimited), with no generated code. Mesh uses it for the few Meshtastic messages it needs. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { PB_VARINT = 0, PB_FIX64 = 1, PB_LEN = 2, PB_FIX32 = 5 };

typedef struct { const uint8_t *p, *end; bool err; } pb_rd_t;
static inline pb_rd_t pb_rd(const void *buf, size_t n) { pb_rd_t r = { buf, (const uint8_t *)buf + n, false }; return r; }
bool pb_next(pb_rd_t *r, uint32_t *field, int *wt);     /* false at the end or on bad data */
uint64_t pb_varint(pb_rd_t *r);
uint32_t pb_fix32(pb_rd_t *r);
float pb_float(pb_rd_t *r);
pb_rd_t pb_sub(pb_rd_t *r, const uint8_t **ptr, size_t *len);   /* a LEN field: its bytes, as a reader too */
void pb_skip(pb_rd_t *r, int wt);
void pb_str(pb_rd_t *r, char *out, size_t cap);         /* a LEN field as a string, cut to fit */

typedef struct { uint8_t *buf; size_t n, cap; bool err; } pb_wr_t;
static inline pb_wr_t pb_wr(void *buf, size_t cap) { pb_wr_t w = { buf, 0, cap, false }; return w; }
void pb_put_varint(pb_wr_t *w, uint32_t field, uint64_t v);
void pb_put_fix32(pb_wr_t *w, uint32_t field, uint32_t v);
void pb_put_bytes(pb_wr_t *w, uint32_t field, const void *data, size_t n);   /* strings and sub-messages */
