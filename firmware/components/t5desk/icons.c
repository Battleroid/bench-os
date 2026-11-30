// Desktop icons: original designs on a 32-unit grid (same shapes as the design spec),
// rendered once per size into an ARGB8888 buffer with LVGL's draw API, then shown as images.
#include <stdio.h>
#include <string.h>
#include "t5desk/plat.h"
#include "t5desk/theme.h"
#include "t5desk/wm.h"
#if LV_USE_LODEPNG
#include "src/libs/lodepng/lodepng.h"
#endif

typedef enum { OP_END, OP_RECT, OP_CIRCLE, OP_LINE, OP_POLY } op_kind_t;
typedef struct {
    op_kind_t k;
    int16_t a, b, c, d;           /* rect x y w h | circle cx cy r - | line x1 y1 x2 y2 */
    uint32_t fill, stroke;        /* 0xff000000 bit = none (use NONE) */
    uint8_t width;                /* stroke width in grid units x 10 */
    const int8_t *pts;            /* OP_POLY: x0 y0 x1 y1 ... */
    uint8_t npts;
} op_t;
#define NONE 0x01000000u
#define R(x, y, w, h, f, s) { OP_RECT, x, y, w, h, f, s, 10, NULL, 0 }
#define C(cx, cy, r, f, s) { OP_CIRCLE, cx, cy, r, 0, f, s, 10, NULL, 0 }
#define L(x1, y1, x2, y2, s, wd) { OP_LINE, x1, y1, x2, y2, NONE, s, wd, NULL, 0 }
#define P(arr, f, s) { OP_POLY, 0, 0, 0, 0, f, s, 10, arr, sizeof(arr) / 2 }
#define END { OP_END, 0, 0, 0, 0, 0, 0, 0, NULL, 0 }

static const int8_t pg_doc[] = { 7, 3, 20, 3, 25, 8, 25, 29, 7, 29 };
static const int8_t pg_sd[] = { 8, 4, 20, 4, 25, 9, 25, 28, 8, 28 };
static const int8_t pg_trash[] = { 8, 10, 24, 10, 22, 28, 10, 28 };
static const int8_t pg_pencil[] = { 14, 27, 16, 21, 25, 12, 28, 15, 19, 24 };
static const int8_t pg_play[] = { 13, 12, 13, 20, 19, 16 };
/* a folder seen from the front, OS 9 style: one silhouette, its tab joined to its back, then a
 * lighter front flap */
static const int8_t pg_folder[] = { 3, 7, 5, 5, 12, 5, 14, 7, 28, 7, 28, 26, 3, 26 };
static const int8_t pg_flap[] = { 3, 11, 28, 11, 28, 26, 3, 26 };
/* a drive in slight perspective: top face, right side (the front is a rect) */
static const int8_t pg_hd_top[] = { 3, 12, 7, 8, 29, 8, 25, 12 };
static const int8_t pg_hd_side[] = { 25, 12, 29, 8, 29, 19, 25, 23 };
/* the generic application: a diamond */
static const int8_t pg_diamond[] = { 16, 3, 29, 16, 16, 29, 3, 16 };
static const int8_t pg_diamond_in[] = { 16, 9, 23, 16, 16, 23, 9, 16 };
/* a page's folded corner */
static const int8_t pg_dogear[] = { 20, 3, 25, 8, 20, 8 };

/* Files: a folder with a page standing up out of it */
static const op_t IC_FILES[] = { P(pg_folder, 0x8a8aee, 0x22226a), R(9, 3, 15, 13, 0xffffff, 0), L(12, 6, 21, 6, 0x808080, 10),
    L(12, 9, 21, 9, 0x808080, 10), P(pg_flap, 0xacacff, 0x22226a), L(4, 12, 27, 12, 0xdedeff, 10), L(4, 25, 27, 25, 0x7272d6, 10), END };
static const op_t IC_DASH[] = { R(3, 5, 26, 22, 0xdedede, 0), R(3, 5, 26, 5, 0xc4c4c4, 0), R(6, 13, 20, 11, 0xeeeeee, 0x808080),
    L(7, 22, 11, 18, 0x1f3fd6, 20), L(11, 18, 14, 20, 0x1f3fd6, 20), L(14, 20, 19, 14, 0x1f3fd6, 20), L(19, 14, 25, 18, 0x1f3fd6, 20), END };
static const op_t IC_REC[] = { R(4, 6, 24, 20, 0xdedede, 0), C(12, 16, 5, 0xc42d16, 0), L(20, 12, 25, 12, 0, 10),
    L(20, 16, 25, 16, 0, 10), L(20, 20, 25, 20, 0, 10), END };
static const op_t IC_MESH[] = { L(10, 20, 14, 13, 0, 10), L(18, 12, 23, 18, 0, 10), L(11, 23, 22, 21, 0, 10),
    C(8, 22, 4, 0x45d6a5, 0), C(16, 10, 4, 0x45d6a5, 0), C(25, 20, 4, 0x45d6a5, 0), END };
static const op_t IC_MEDIA[] = { R(3, 7, 26, 18, 0x17150f, 0), R(5, 9, 3, 2, 0xdedede, NONE), R(12, 9, 3, 2, 0xdedede, NONE),
    R(19, 9, 3, 2, 0xdedede, NONE), R(5, 22, 3, 2, 0xdedede, NONE), R(12, 22, 3, 2, 0xdedede, NONE), R(19, 22, 3, 2, 0xdedede, NONE),
    P(pg_play, 0xffd23f, 0), END };
static const op_t IC_SOUND[] = { R(12, 4, 8, 14, 0xdedede, 0), L(8, 14, 10, 19, 0, 10), L(24, 14, 22, 19, 0, 10),
    L(10, 19, 16, 22, 0, 10), L(22, 19, 16, 22, 0, 10), L(16, 22, 16, 27, 0, 10), L(11, 27, 21, 27, 0, 10), END };
static const op_t IC_CAMERA[] = { R(10, 7, 9, 4, 0xa8a8a8, 0), R(3, 10, 26, 16, 0xa8a8a8, 0), C(16, 18, 6, 0x17150f, 0),
    C(14, 16, 2, 0x8d9fff, NONE), END };
static const op_t IC_CONSOLE[] = { R(3, 5, 26, 22, 0x17150f, 0), L(7, 12, 11, 15, 0x4cd39f, 20), L(11, 15, 7, 18, 0x4cd39f, 20),
    L(13, 19, 20, 19, 0x4cd39f, 20), END };
static const op_t IC_EDITOR[] = { P(pg_doc, 0xffffff, 0), L(10, 12, 19, 12, 0x808080, 10), L(10, 15, 21, 15, 0x808080, 10),
    L(10, 18, 17, 18, 0x808080, 10), P(pg_pencil, 0xffd23f, 0), END };
static const op_t IC_PANELS[] = { R(3, 5, 26, 22, 0xdedede, 0), L(9, 8, 9, 24, 0x808080, 10), L(16, 8, 16, 24, 0x808080, 10),
    L(23, 8, 23, 24, 0x808080, 10), R(6, 11, 6, 4, 0x1f3fd6, 0), R(13, 17, 6, 4, 0x1f3fd6, 0), R(20, 13, 6, 4, 0x1f3fd6, 0), END };
/* a hard disk: a gray box in slight perspective, its slot and a green light on the front */
static const op_t IC_INTERNAL[] = { P(pg_hd_top, 0xececec, 0), P(pg_hd_side, 0x9a9a9a, 0), R(3, 12, 23, 12, 0xcdcdcd, 0),
    L(4, 13, 24, 13, 0xffffff, 10), L(10, 18, 22, 18, 0x7a7a7a, 10), R(5, 19, 3, 2, 0x2ec26a, NONE), END };
static const op_t IC_SD[] = { P(pg_sd, 0x3a3a3a, 0), R(11, 6, 2, 5, 0xffd23f, NONE), R(14, 6, 2, 5, 0xffd23f, NONE),
    R(17, 6, 2, 5, 0xffd23f, NONE), R(10, 15, 13, 9, 0xdedede, 0), END };
static const op_t IC_USB[] = { R(11, 4, 10, 8, 0xdedede, 0), R(13, 6, 2, 2, 0, NONE), R(17, 6, 2, 2, 0, NONE),
    R(9, 12, 14, 17, 0x1f3fd6, 0), END };
static const op_t IC_TRASH[] = { P(pg_trash, 0xc4c4c4, 0), R(6, 7, 20, 3, 0xdedede, 0), R(13, 5, 6, 2, 0xdedede, 0),
    L(12, 13, 13, 25, 0x808080, 10), L(16, 13, 16, 25, 0x808080, 10), L(20, 13, 19, 25, 0x808080, 10), END };
static const op_t IC_FOLDER[] = { P(pg_folder, 0x8a8aee, 0x22226a), P(pg_flap, 0xacacff, 0x22226a), L(4, 12, 27, 12, 0xdedeff, 10),
    L(4, 25, 27, 25, 0x7272d6, 10), END };
static const op_t IC_DOC[] = { P(pg_doc, 0xffffff, 0), P(pg_dogear, 0xd0d0d0, 0), L(10, 12, 22, 12, 0x808080, 10), L(10, 15, 22, 15, 0x808080, 10),
    L(10, 18, 22, 18, 0x808080, 10), L(10, 21, 18, 21, 0x808080, 10), END };
/* a processor: a dark square with pins on every side */
static const op_t IC_CHIP[] = { L(11, 4, 11, 28, 0x808080, 14), L(16, 4, 16, 28, 0x808080, 14), L(21, 4, 21, 28, 0x808080, 14),
    L(4, 11, 28, 11, 0x808080, 14), L(4, 16, 28, 16, 0x808080, 14), L(4, 21, 28, 21, 0x808080, 14),
    R(7, 7, 18, 18, 0x3a3a3a, 0), R(11, 11, 10, 10, 0x5a5a5a, NONE), C(10, 10, 1, 0xdedede, NONE), END };
/* an application, as OS 9 drew a generic one: a diamond */
static const op_t IC_APP[] = { P(pg_diamond, 0xd6d6d6, 0), P(pg_diamond_in, 0x5a6ee8, 0), L(16, 5, 27, 16, 0xffffff, 10), END };
static const op_t IC_LUA[] = { P(pg_doc, 0xffffff, 0), C(16, 18, 6, 0x1f3fd6, 0), C(20, 14, 2, 0xffffff, NONE), END };
static const op_t IC_CHART[] = { P(pg_doc, 0xffffff, 0), L(10, 24, 14, 18, 0x1f3fd6, 15), L(14, 18, 17, 21, 0x1f3fd6, 15),
    L(17, 21, 22, 13, 0x1f3fd6, 15), END };

static const int8_t pg_cone[] = { 9, 12, 17, 5, 17, 27, 9, 20 };
static const op_t IC_SPEAKER[] = { R(4, 12, 6, 8, 0xdedede, 0), P(pg_cone, 0xdedede, 0), L(21, 12, 23, 16, 0, 20), L(23, 16, 21, 20, 0, 20),
    L(24, 8, 28, 16, 0, 20), L(28, 16, 24, 24, 0, 20), END };
static const op_t IC_BRIGHT[] = { C(16, 16, 7, 0xffd23f, 0), L(16, 3, 16, 6, 0, 20), L(16, 26, 16, 29, 0, 20), L(3, 16, 6, 16, 0, 20),
    L(26, 16, 29, 16, 0, 20), L(7, 7, 9, 9, 0, 20), L(23, 23, 25, 25, 0, 20), L(7, 25, 9, 23, 0, 20), L(23, 9, 25, 7, 0, 20), END };
static const op_t IC_LOCK[] = { L(11, 15, 11, 10, 0, 30), L(11, 10, 14, 6, 0, 30), L(14, 6, 18, 6, 0, 30), L(18, 6, 21, 10, 0, 30),
    L(21, 10, 21, 15, 0, 30), R(7, 14, 18, 14, 0xd6b04a, 0), R(15, 18, 2, 6, 0, NONE), END };

/* chart types, for the Type pop-up */
static const op_t IC_C_LINE[] = { R(3, 5, 26, 22, 0xffffff, 0), L(6, 22, 11, 15, 0x1f3fd6, 25), L(11, 15, 16, 19, 0x1f3fd6, 25),
    L(16, 19, 21, 10, 0x1f3fd6, 25), L(21, 10, 26, 13, 0x1f3fd6, 25), END };
static const op_t IC_C_BARS[] = { R(3, 5, 26, 22, 0xffffff, 0), R(7, 15, 4, 10, 0x1f3fd6, NONE), R(14, 9, 4, 16, 0x1f3fd6, NONE),
    R(21, 18, 4, 7, 0x6e695f, NONE), END };
static const op_t IC_C_HIST[] = { R(3, 5, 26, 22, 0xffffff, 0), R(6, 20, 3, 5, 0x7b3fa8, NONE), R(9, 15, 3, 10, 0x7b3fa8, NONE),
    R(12, 10, 3, 15, 0x7b3fa8, NONE), R(15, 8, 3, 17, 0x7b3fa8, NONE), R(18, 12, 3, 13, 0x7b3fa8, NONE), R(21, 17, 3, 8, 0x7b3fa8, NONE),
    R(24, 21, 2, 4, 0x7b3fa8, NONE), END };
static const op_t IC_C_GAUGE[] = { R(3, 5, 26, 22, 0xffffff, 0), C(16, 22, 10, 0xd6e6e3, NONE), C(16, 22, 6, 0xffffff, NONE),
    R(4, 22, 24, 4, 0xffffff, NONE), L(16, 22, 11, 13, 0, 20), C(16, 22, 2, 0, NONE), END };
static const op_t IC_C_STAT[] = { R(3, 5, 26, 22, 0xffffff, 0), R(7, 9, 10, 8, 0, NONE), R(9, 11, 6, 4, 0xffffff, NONE),
    L(7, 22, 12, 19, 0x1f3fd6, 15), L(12, 19, 17, 21, 0x1f3fd6, 15), L(17, 21, 25, 14, 0x1f3fd6, 15), END };

/* Bench OS logo: an instrument dial (original design). */
static const op_t IC_BENCH[] = { C(16, 16, 14, 0x1f3fd6, 0), C(16, 16, 11, 0xfaf8f3, 0), L(6, 19, 8, 18, 0, 15), L(8, 9, 10, 11, 0, 15),
    L(16, 5, 16, 8, 0, 15), L(24, 9, 22, 11, 0, 15), L(26, 19, 24, 18, 0xc42d16, 15), L(16, 17, 23, 10, 0xc42d16, 25),
    C(16, 17, 2, 0, NONE), R(11, 22, 10, 3, 0xffd23f, 0), END };

/* the app suite (original drawings) */
static const int8_t pg_fold[] = { 5, 5, 27, 5, 27, 21, 21, 27, 5, 27 };
static const int8_t pg_corner[] = { 21, 27, 21, 21, 27, 21 };
static const int8_t pg_mount[] = { 6, 24, 13, 14, 18, 20, 21, 17, 26, 24 };
static const int8_t pg_handle[] = { 18, 20, 21, 18, 28, 26, 26, 28 };
static const op_t IC_APPS[] = { P(pg_folder, 0x8a8aee, 0x22226a), P(pg_flap, 0xacacff, 0x22226a), L(4, 12, 27, 12, 0xdedeff, 10),
    R(8, 14, 5, 5, 0xffd23f, 0), R(14, 14, 5, 5, 0x45d6a5, 0), R(20, 14, 5, 5, 0xc42d16, 0), R(8, 20, 5, 4, 0x1f3fd6, 0),
    R(14, 20, 5, 4, 0xffffff, 0), END };
static const op_t IC_CALC[] = { R(7, 3, 19, 26, 0xc4c4c4, 0), R(10, 6, 13, 6, 0x9fb59a, 0), R(10, 15, 3, 3, 0xffffff, 0), R(15, 15, 3, 3, 0xffffff, 0),
    R(20, 15, 3, 3, 0xffd23f, 0), R(10, 20, 3, 3, 0xffffff, 0), R(15, 20, 3, 3, 0xffffff, 0), R(20, 20, 3, 3, 0xffd23f, 0),
    R(10, 25, 8, 2, 0xffffff, 0), R(20, 25, 3, 2, 0x1f3fd6, 0), END };
static const op_t IC_STICKY[] = { P(pg_fold, 0xfff27a, 0), P(pg_corner, 0xe0c84a, 0), L(9, 11, 23, 11, 0x8a7a2a, 10), L(9, 15, 23, 15, 0x8a7a2a, 10),
    L(9, 19, 18, 19, 0x8a7a2a, 10), END };
static const op_t IC_CLOCK[] = { C(16, 16, 12, 0xffffff, 0), C(16, 16, 10, NONE, 0xc4c4c4), L(16, 16, 16, 9, 0, 20), L(16, 16, 21, 19, 0, 15),
    C(16, 16, 1, 0xc42d16, NONE), END };
static const op_t IC_PICTURE[] = { R(3, 6, 26, 20, 0xffffff, 0), R(5, 8, 22, 16, 0xb9d4ff, NONE), C(22, 12, 3, 0xffd23f, NONE),
    P(pg_mount, 0x0b7a5c, NONE), END };
static const op_t IC_FIND[] = { P(pg_handle, 0x6e695f, 0), C(13, 13, 9, 0xd8e6ff, 0), C(13, 13, 6, NONE, 0x808080), L(9, 11, 11, 9, 0xffffff, 15), END };
static const op_t IC_CALENDAR[] = { R(5, 5, 22, 23, 0xffffff, 0), R(5, 5, 22, 6, 0xc42d16, 0), R(10, 3, 2, 5, 0x6e695f, NONE), R(20, 3, 2, 5, 0x6e695f, NONE),
    L(5, 16, 27, 16, 0xc4c4c4, 10), L(5, 21, 27, 21, 0xc4c4c4, 10), L(12, 11, 12, 28, 0xc4c4c4, 10), L(19, 11, 19, 28, 0xc4c4c4, 10),
    R(20, 17, 6, 4, 0x8d9fff, NONE), END };
static const op_t IC_PUZZLE[] = { R(4, 4, 24, 24, 0x6e695f, 0), R(6, 6, 6, 6, 0xffd23f, 0), R(13, 6, 6, 6, 0x45d6a5, 0), R(20, 6, 6, 6, 0x8d9fff, 0),
    R(6, 13, 6, 6, 0x8d9fff, 0), R(13, 13, 6, 6, 0xffd23f, 0), R(20, 13, 6, 6, 0x45d6a5, 0), R(6, 20, 6, 6, 0x45d6a5, 0), R(13, 20, 6, 6, 0x8d9fff, 0), END };
static const op_t IC_KEYBOARD[] = { R(2, 10, 28, 14, 0xc4c4c4, 0), R(5, 13, 3, 3, 0xffffff, 0), R(9, 13, 3, 3, 0xffffff, 0), R(13, 13, 3, 3, 0xffffff, 0),
    R(17, 13, 3, 3, 0xffffff, 0), R(21, 13, 3, 3, 0xffffff, 0), R(25, 13, 3, 3, 0xffd23f, 0), R(7, 18, 3, 3, 0xffffff, 0), R(11, 18, 11, 3, 0xffffff, 0),
    R(23, 18, 3, 3, 0xffffff, 0), END };
static const op_t IC_GRAPH[] = { R(3, 3, 26, 26, 0xffffff, 0), L(6, 16, 26, 16, 0x808080, 10), L(9, 6, 9, 26, 0x808080, 10),
    L(6, 21, 10, 12, 0xc42d16, 20), L(10, 12, 14, 9, 0xc42d16, 20), L(14, 9, 18, 13, 0xc42d16, 20), L(18, 13, 22, 21, 0xc42d16, 20), L(22, 21, 26, 23, 0xc42d16, 20), END };
/* the backpack's sensor apps: a heat spot in a dark frame; a cloud with drifting specks */
static const op_t IC_THERMAL[] = { R(3, 6, 26, 20, 0x17150f, 0), R(5, 8, 22, 16, 0x20005a, NONE), C(16, 16, 7, 0xb4146e, NONE),
    C(16, 16, 5, 0xe6461e, NONE), C(16, 16, 3, 0xfa9600, NONE), C(16, 16, 1, 0xffdc3c, NONE), L(22, 4, 25, 4, 0, 15), END };
static const op_t IC_AIR[] = { C(11, 19, 6, 0xd8e6ff, 0), C(18, 14, 7, 0xd8e6ff, 0), C(24, 19, 5, 0xd8e6ff, 0), R(8, 19, 18, 6, 0xd8e6ff, NONE),
    C(11, 19, 5, 0xd8e6ff, NONE), C(18, 14, 6, 0xd8e6ff, NONE), C(24, 19, 4, 0xd8e6ff, NONE), L(8, 25, 25, 25, 0, 10),
    C(6, 9, 1, 0x0b7a5c, NONE), C(11, 6, 1, 0x0b7a5c, NONE), C(27, 9, 1, 0x0b7a5c, NONE), END };

/* games (optional apps use it): a gray gamepad with a cross and two buttons */
static const op_t IC_GAME[] = { C(9, 18, 6, 0xc4c4c4, 0), C(23, 18, 6, 0xc4c4c4, 0), R(9, 12, 14, 12, 0xc4c4c4, NONE),
    L(9, 12, 23, 12, 0, 10), C(9, 18, 5, 0xc4c4c4, NONE), C(23, 18, 5, 0xc4c4c4, NONE),
    R(7, 16, 6, 2, 0x3a3a3a, NONE), R(9, 14, 2, 6, 0x3a3a3a, NONE), C(21, 19, 1, 0xc42d16, NONE), C(25, 16, 1, 0x1f3fd6, NONE), END };

/* onboard sensors: a round bubble level; a meter with a needle */
static const op_t IC_MOTION[] = { C(16, 16, 12, 0xe8f2e0, 0), C(16, 16, 6, NONE, 0x808080), L(4, 16, 28, 16, 0x808080, 10),
    L(16, 4, 16, 28, 0x808080, 10), C(19, 13, 3, 0x0b7a5c, 0), END };
static const op_t IC_METER[] = { R(3, 7, 26, 18, 0xffffff, 0), R(6, 20, 3, 3, 0x0b7a5c, NONE), R(10, 17, 3, 6, 0x0b7a5c, NONE),
    R(14, 14, 3, 9, 0x0b7a5c, NONE), R(18, 11, 3, 12, 0xb07d00, NONE), R(22, 10, 3, 13, 0xc42d16, NONE), END };

/* a globe: Web Sharing */
static const op_t IC_WEB[] = { C(16, 16, 12, 0x9cc8f0, 0), L(16, 4, 16, 28, 0x1f3fd6, 10), L(4, 16, 28, 16, 0x1f3fd6, 10),
    L(7, 10, 25, 10, 0x1f3fd6, 10), L(7, 22, 25, 22, 0x1f3fd6, 10), L(11, 6, 11, 26, 0x1f3fd6, 10), L(21, 6, 21, 26, 0x1f3fd6, 10),
    C(16, 16, 12, NONE, 0), END };

static const struct { const char *name; const op_t *ops; } ICONS[] = {
    { "web", IC_WEB },
    { "thermal", IC_THERMAL }, { "air", IC_AIR }, { "game", IC_GAME }, { "motion", IC_MOTION }, { "meter", IC_METER },
    { "apps", IC_APPS }, { "calc", IC_CALC }, { "sticky", IC_STICKY }, { "clock", IC_CLOCK }, { "picture", IC_PICTURE }, { "find", IC_FIND },
    { "calendar", IC_CALENDAR }, { "puzzle", IC_PUZZLE }, { "keyboard", IC_KEYBOARD }, { "graph", IC_GRAPH },
    { "bench", IC_BENCH },
    { "files", IC_FILES }, { "dashboards", IC_DASH }, { "recorder", IC_REC }, { "mesh", IC_MESH }, { "media", IC_MEDIA },
    { "sound", IC_SOUND }, { "camera", IC_CAMERA }, { "console", IC_CONSOLE }, { "editor", IC_EDITOR }, { "panels", IC_PANELS },
    { "internal", IC_INTERNAL }, { "sd", IC_SD }, { "usb", IC_USB }, { "trash", IC_TRASH }, { "folder", IC_FOLDER },
    { "doc", IC_DOC }, { "chip", IC_CHIP }, { "app", IC_APP }, { "lua", IC_LUA }, { "chart", IC_CHART }, { "bright", IC_BRIGHT }, { "lock", IC_LOCK }, { "speaker", IC_SPEAKER },
    { "c_line", IC_C_LINE }, { "c_bars", IC_C_BARS }, { "c_hist", IC_C_HIST }, { "c_gauge", IC_C_GAUGE }, { "c_stat", IC_C_STAT },
};

typedef struct { char *name; int px; lv_draw_buf_t *buf; } cache_t;
static cache_t s_cache[128];   /* every name x size drawn; uncached renders would leak */
static int s_ncache;

static lv_color_t col(uint32_t c) { return lv_color_hex(c & 0xffffff); }

static void draw_ops(lv_layer_t *layer, const op_t *ops, float s, int ox, int oy, bool shadow)
{
    for (const op_t *o = ops; o->k != OP_END; o++) {
        uint32_t fill = shadow ? 0 : o->fill, stroke = shadow ? 0 : o->stroke;
        lv_opa_t opa = shadow ? LV_OPA_40 : LV_OPA_COVER;
        int line = LV_MAX(1, (int)(s * o->width / 10 + 0.5f));
        if (o->k == OP_RECT) {
            lv_draw_rect_dsc_t d;
            lv_draw_rect_dsc_init(&d);
            lv_area_t a = { ox + (int)(o->a * s), oy + (int)(o->b * s), ox + (int)((o->a + o->c) * s) - 1, oy + (int)((o->b + o->d) * s) - 1 };
            d.bg_opa = (o->fill & NONE) ? LV_OPA_TRANSP : opa;
            d.bg_color = col(fill);
            if (!(o->stroke & NONE) && !shadow) { d.border_width = line; d.border_color = col(stroke); d.border_opa = LV_OPA_COVER; }
            lv_draw_rect(layer, &d, &a);
        } else if (o->k == OP_CIRCLE) {
            lv_draw_rect_dsc_t d;
            lv_draw_rect_dsc_init(&d);
            int r = (int)(o->c * s);
            lv_area_t a = { ox + (int)(o->a * s) - r, oy + (int)(o->b * s) - r, ox + (int)(o->a * s) + r, oy + (int)(o->b * s) + r };
            d.radius = LV_RADIUS_CIRCLE;
            d.bg_opa = (o->fill & NONE) ? LV_OPA_TRANSP : opa;
            d.bg_color = col(fill);
            if (!(o->stroke & NONE) && !shadow) { d.border_width = line; d.border_color = col(stroke); d.border_opa = LV_OPA_COVER; }
            lv_draw_rect(layer, &d, &a);
        } else if (o->k == OP_LINE) {
            lv_draw_line_dsc_t d;
            lv_draw_line_dsc_init(&d);
            d.color = col(stroke);
            d.opa = opa;
            d.width = line;
            d.round_start = d.round_end = 1;
            d.p1 = (lv_point_precise_t){ ox + o->a * s, oy + o->b * s };
            d.p2 = (lv_point_precise_t){ ox + o->c * s, oy + o->d * s };
            lv_draw_line(layer, &d);
        } else if (o->k == OP_POLY) {
            lv_draw_triangle_dsc_t t;
            lv_draw_triangle_dsc_init(&t);
            t.color = col(fill);
            t.opa = opa;
            for (int i = 1; i + 1 < o->npts; i++) {   /* convex fan */
                t.p[0] = (lv_point_precise_t){ ox + o->pts[0] * s, oy + o->pts[1] * s };
                t.p[1] = (lv_point_precise_t){ ox + o->pts[2 * i] * s, oy + o->pts[2 * i + 1] * s };
                t.p[2] = (lv_point_precise_t){ ox + o->pts[2 * i + 2] * s, oy + o->pts[2 * i + 3] * s };
                lv_draw_triangle(layer, &t);
            }
            if (!shadow && o->npts > 3) {        /* the fan's inner edges, anti-aliased on both sides, left faint seams */
                lv_draw_line_dsc_t f;
                lv_draw_line_dsc_init(&f);
                f.color = col(fill);
                f.width = LV_MAX(1, (int32_t)(s + 0.5f));
                for (int i = 2; i + 1 < o->npts; i++) {
                    f.p1 = (lv_point_precise_t){ ox + o->pts[0] * s, oy + o->pts[1] * s };
                    f.p2 = (lv_point_precise_t){ ox + o->pts[2 * i] * s, oy + o->pts[2 * i + 1] * s };
                    lv_draw_line(layer, &f);
                }
            }
            if (!shadow) {
                lv_draw_line_dsc_t d;
                lv_draw_line_dsc_init(&d);
                d.color = col(stroke);
                d.width = line;
                for (int i = 0; i < o->npts; i++) {
                    int j = (i + 1) % o->npts;
                    d.p1 = (lv_point_precise_t){ ox + o->pts[2 * i] * s, oy + o->pts[2 * i + 1] * s };
                    d.p2 = (lv_point_precise_t){ ox + o->pts[2 * j] * s, oy + o->pts[2 * j + 1] * s };
                    lv_draw_line(layer, &d);
                }
            }
        }
    }
}

static lv_draw_buf_t *render(const op_t *ops, int px)
{
    lv_draw_buf_t *buf = lv_draw_buf_create(px, px, LV_COLOR_FORMAT_ARGB8888, LV_STRIDE_AUTO);
    if (!buf) return NULL;
    lv_draw_buf_clear(buf, NULL);
    /* One canvas, kept on a screen that is never shown or cleaned: deleting a canvas trips
     * LVGL 9.6's destructor, which drops the cache for &draw_buf instead of draw_buf. */
    static lv_obj_t *cv;
    if (!cv || !lv_obj_is_valid(cv)) cv = lv_canvas_create(lv_obj_create(NULL));
    lv_canvas_set_draw_buf(cv, buf);
    lv_layer_t layer;
    lv_canvas_init_layer(cv, &layer);
    float s = px / 33.0f;
    int sh = LV_MAX(1, (int)(s + 0.5f));
    draw_ops(&layer, ops, s, sh, sh, true);       /* 1-unit drop shadow */
    draw_ops(&layer, ops, s, 0, 0, false);
    lv_canvas_finish_layer(cv, &layer);
    return buf;
}

/* A PNG file (a Lua app's icon.png) scaled to px x px with a box filter, into ARGB8888. */
static lv_draw_buf_t *png_render(const char *dev_path, int px)
{
#if LV_USE_LODEPNG
    char real[220];
    plat_path(dev_path, real, sizeof real);
    FILE *f = fopen(real, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 256 * 1024) { fclose(f); return NULL; }
    unsigned char *png = lv_malloc((size_t)n);
    bool ok = png && fread(png, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    /* LVGL's copy of lodepng hands back an lv_draw_buf_t (RGBA bytes), not a plain pixel array */
    unsigned char *out = NULL;
    unsigned w = 0, h = 0;
    unsigned err = ok ? lodepng_decode32(&out, &w, &h, png, (size_t)n) : 1;
    lv_draw_buf_t *dec = (lv_draw_buf_t *)out;
    ok = ok && err == 0 && dec && w && h && w <= 512 && h <= 512;
    lv_free(png);
    if (!ok) { LV_LOG_WARN("icon %s: PNG not decoded (%u)", dev_path, err); if (dec) lv_draw_buf_destroy(dec); return NULL; }
    const uint8_t *rgba = dec->data;
    uint32_t sstride = dec->header.stride ? dec->header.stride : 4 * w;
    lv_draw_buf_t *buf = lv_draw_buf_create(px, px, LV_COLOR_FORMAT_ARGB8888, LV_STRIDE_AUTO);
    if (buf) {
        for (int y = 0; y < px; y++) {
            uint8_t *row = buf->data + y * buf->header.stride;
            unsigned y0 = y * h / px, y1 = LV_MAX(y0 + 1, (unsigned)(y + 1) * h / px);
            for (int x = 0; x < px; x++) {
                unsigned x0 = x * w / px, x1 = LV_MAX(x0 + 1, (unsigned)(x + 1) * w / px);
                uint32_t r = 0, g = 0, b = 0, a = 0, cnt = 0;
                for (unsigned yy = y0; yy < y1; yy++)
                    for (unsigned xx = x0; xx < x1; xx++) {
                        const unsigned char *p = rgba + yy * sstride + 4 * xx;
                        r += p[0] * p[3]; g += p[1] * p[3]; b += p[2] * p[3]; a += p[3]; cnt++;
                    }
                uint8_t *o = row + 4 * x;                     /* LVGL ARGB8888 is B, G, R, A in memory */
                o[0] = a ? b / a : 0; o[1] = a ? g / a : 0; o[2] = a ? r / a : 0; o[3] = cnt ? a / cnt : 0;
            }
        }
    }
    lv_draw_buf_destroy(dec);
    return buf;
#else
    (void)dev_path; (void)px;
    return NULL;
#endif
}

int wm__icon_count(void) { return (int)(sizeof ICONS / sizeof ICONS[0]); }     /* the sim's icon sheet */
const char *wm__icon_name(int i) { return i >= 0 && i < wm__icon_count() ? ICONS[i].name : NULL; }
bool wm__icon_buf(const void *buf)
{
    for (int i = 0; i < s_ncache; i++) if (s_cache[i].buf == buf) return true;
    return false;
}
lv_obj_t *wm_icon(lv_obj_t *parent, const char *name, int size_pt)
{
    int px = PT(size_pt);
    const op_t *ops = IC_APP;
    for (size_t i = 0; i < sizeof ICONS / sizeof ICONS[0]; i++) if (!strcmp(ICONS[i].name, name)) { ops = ICONS[i].ops; break; }
    lv_draw_buf_t *buf = NULL;
    for (int i = 0; i < s_ncache; i++) if (s_cache[i].px == px && !strcmp(s_cache[i].name, name)) { buf = s_cache[i].buf; break; }
    if (!buf) {
        if (name[0] == '/') buf = png_render(name, px);          /* a file path: an app's PNG icon */
        if (!buf) buf = render(ops, px);
        if (buf && s_ncache < (int)(sizeof s_cache / sizeof s_cache[0])) s_cache[s_ncache++] = (cache_t){ lv_strdup(name), px, buf };
    }
    lv_obj_t *img = lv_image_create(parent);
    if (buf) lv_image_set_src(img, buf);
    lv_obj_set_size(img, px, px);
    return img;
}
