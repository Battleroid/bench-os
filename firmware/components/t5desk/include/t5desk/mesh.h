#pragma once
/* Mesh: a Meshtastic node on the USB-A port, through its serial API (frames of 0x94 0xC3, a
 * 16-bit big-endian length, then one protobuf; ToRadio to the node, FromRadio back). Its own
 * small codec (pb.h) with the field numbers from Meshtastic's public docs, checked against a
 * real node's frames.
 *
 * The service runs on its own thread: it finds the node, asks for its node list and channels,
 * then keeps the lists below up to date as packets arrive. Read them from the UI task with
 * mesh_lock() held; mesh_version() changes whenever something does. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MESH_BROADCAST 0xffffffffu
#define MESH_MAX_NODES 80
#define MESH_MAX_MSGS 160
#define MESH_MAX_CHANNELS 8
#define MESH_TEXT_MAX 228          /* Meshtastic's text payload limit, in bytes */

typedef enum { MESH_NONE, MESH_CONNECTING, MESH_READY } mesh_state_t;

typedef struct {
    uint32_t num;
    char id[12], long_name[40], short_name[8];
    int hw_model, role;
    uint32_t last_heard;           /* Unix time, 0 = never */
    float snr;
    int hops;                      /* -1 unknown */
    bool has_pos;
    int32_t lat_i, lon_i;          /* degrees x 1e7 */
    int32_t alt;                   /* m */
    uint32_t pos_time;             /* Unix time of the last position (its own time, else when it came) */
    int sats, fix_type;            /* GPS: satellites in view, fix (2 2D, 3 3D; 0 unknown) */
    int loc_source;                /* 1 set by hand, 2 its own GPS, 3 an outside source (a phone) */
    bool has_dev;                  /* device metrics */
    int battery;                   /* 0..100, 101 = on external power, -1 unknown */
    float voltage, chan_util, air_util;
    uint32_t uptime_s;
    bool has_env;                  /* environment telemetry */
    float temp_c, humidity, pressure_hpa;
} mesh_node_t;

typedef struct {
    uint32_t from, to, id;
    int channel;
    uint32_t time;                 /* Unix time (rx_time, or ours when sending) */
    bool mine;
    int ack;                       /* mine: 0 sent, 1 delivered, -1 failed */
    char text[MESH_TEXT_MAX + 1];
} mesh_msg_t;

typedef struct { int index, role; char name[16]; } mesh_channel_t;   /* role 0 off, 1 primary, 2 secondary */

typedef struct {
    mesh_state_t state;
    uint32_t my_num;
    char firmware[24];
    char status[64];               /* "Plug a Meshtastic node into the USB-A port", ... */
    int nnodes, nmsgs, nchannels;
    mesh_node_t nodes[MESH_MAX_NODES];
    mesh_msg_t msgs[MESH_MAX_MSGS];        /* oldest first */
    mesh_channel_t channels[MESH_MAX_CHANNELS];
    uint32_t rx_frames, rx_packets, bad_frames;
} mesh_t;

void mesh_start(void);                    /* once, at boot: the service waits for a node */
/* A second client of the node (the Bluetooth bridge to the phone app): tap gets every FromRadio
 * frame (the raw protobuf, on the mesh thread); mesh_send_raw queues a ToRadio frame. */
typedef void (*mesh_tap_fn)(const uint8_t *pb, size_t n);
void mesh_set_tap(mesh_tap_fn fn);
bool mesh_send_raw(const uint8_t *pb, size_t n);
bool mesh_link_open(void);         /* a node is plugged in and the serial link is up */
void mesh_lock(void);
void mesh_unlock(void);
const mesh_t *mesh_get(void);             /* with mesh_lock() held */
uint32_t mesh_version(void);
const mesh_node_t *mesh_node(const mesh_t *m, uint32_t num);   /* with the lock; NULL if unknown */
bool mesh_send_text(int channel, uint32_t to, const char *text);   /* any task; false if not ready or too long */
const char *mesh_channel_name(const mesh_t *m, int index);     /* "Primary" for an unnamed primary channel */

/* The frame codec on its own, for tests: feed bytes, get whole payloads. */
typedef struct { int st, len, got; uint8_t buf[512]; } mesh_framer_t;
int mesh_framer_feed(mesh_framer_t *f, uint8_t c);     /* payload length when a frame completes, else -1 */
size_t mesh_frame(uint8_t *out, size_t cap, const uint8_t *payload, size_t n);   /* header + payload */
void mesh_test_feed(const uint8_t *fromradio, size_t n, uint32_t config_id);       /* tests: decode one FromRadio */
