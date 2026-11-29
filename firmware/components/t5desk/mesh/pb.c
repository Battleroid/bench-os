// Protobuf wire format, reading and writing (see pb.h). Portable.
#include <string.h>
#include "t5desk/pb.h"

static uint64_t raw_varint(pb_rd_t *r)
{
    uint64_t v = 0;
    for (int s = 0; s < 64; s += 7) {
        if (r->p >= r->end) { r->err = true; return 0; }
        uint8_t c = *r->p++;
        v |= (uint64_t)(c & 0x7f) << s;
        if (c < 0x80) return v;
    }
    r->err = true;
    return 0;
}
bool pb_next(pb_rd_t *r, uint32_t *field, int *wt)
{
    if (r->err || r->p >= r->end) return false;
    uint64_t k = raw_varint(r);
    *field = (uint32_t)(k >> 3);
    *wt = (int)(k & 7);
    if (r->err || *field == 0) { r->err = true; return false; }
    return true;
}
uint64_t pb_varint(pb_rd_t *r) { return raw_varint(r); }
uint32_t pb_fix32(pb_rd_t *r)
{
    if (r->end - r->p < 4) { r->err = true; r->p = r->end; return 0; }
    uint32_t v = r->p[0] | (uint32_t)r->p[1] << 8 | (uint32_t)r->p[2] << 16 | (uint32_t)r->p[3] << 24;
    r->p += 4;
    return v;
}
float pb_float(pb_rd_t *r) { uint32_t v = pb_fix32(r); float f; memcpy(&f, &v, 4); return f; }
pb_rd_t pb_sub(pb_rd_t *r, const uint8_t **ptr, size_t *len)
{
    uint64_t n = raw_varint(r);
    pb_rd_t s = { r->p, r->p, false };
    if (r->err || n > (uint64_t)(r->end - r->p)) { r->err = true; r->p = r->end; s.err = true; if (len) *len = 0; return s; }
    s.end = r->p + n;
    if (ptr) *ptr = r->p;
    if (len) *len = (size_t)n;
    r->p += n;
    return s;
}
void pb_skip(pb_rd_t *r, int wt)
{
    switch (wt) {
    case PB_VARINT: raw_varint(r); break;
    case PB_FIX64: if (r->end - r->p < 8) r->err = true; else r->p += 8; break;
    case PB_FIX32: if (r->end - r->p < 4) r->err = true; else r->p += 4; break;
    case PB_LEN: pb_sub(r, NULL, NULL); break;
    default: r->err = true; break;
    }
}
void pb_str(pb_rd_t *r, char *out, size_t cap)
{
    const uint8_t *p;
    size_t n;
    pb_sub(r, &p, &n);
    if (r->err || !cap) { if (cap) out[0] = 0; return; }
    if (n >= cap) {
        n = cap - 1;
        while (n && (p[n] & 0xc0) == 0x80) n--;       /* don't cut a UTF-8 character in half */
    }
    memcpy(out, p, n);
    out[n] = 0;
}

static void put_raw(pb_wr_t *w, uint64_t v)
{
    do {
        if (w->n >= w->cap) { w->err = true; return; }
        uint8_t c = v & 0x7f;
        v >>= 7;
        w->buf[w->n++] = c | (v ? 0x80 : 0);
    } while (v);
}
void pb_put_varint(pb_wr_t *w, uint32_t field, uint64_t v) { put_raw(w, (uint64_t)field << 3 | PB_VARINT); put_raw(w, v); }
void pb_put_fix32(pb_wr_t *w, uint32_t field, uint32_t v)
{
    put_raw(w, (uint64_t)field << 3 | PB_FIX32);
    if (w->cap - w->n < 4) { w->err = true; return; }
    for (int i = 0; i < 4; i++) w->buf[w->n++] = (uint8_t)(v >> (8 * i));
}
void pb_put_bytes(pb_wr_t *w, uint32_t field, const void *data, size_t n)
{
    put_raw(w, (uint64_t)field << 3 | PB_LEN);
    put_raw(w, n);
    if (w->cap - w->n < n) { w->err = true; return; }
    memcpy(w->buf + w->n, data, n);
    w->n += n;
}
