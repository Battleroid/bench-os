/* Wi-Fi through the Tab5's ESP32-C6 (esp_hosted over SDIO), for Bench OS.
 *
 * A small station-only take on tab5os's t5_net (Apache-2.0): power the C6, bring the link up,
 * scan, join, remember networks (sealed with this chip's key, t5_storage/secret.h), rejoin
 * them, and set the clock from SNTP once connected. No Bluetooth, sockets API or C6 updates.
 * Every call is safe from any task; the work happens on the wifi task.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "t5_core/err.h"

#define T5_WIFI_SSID_LEN 33
#define T5_WIFI_PASS_LEN 65
#define T5_WIFI_MAX_SAVED 8
#define T5_WIFI_MAX_SCAN 24

typedef enum {
    T5_WIFI_OFF,          /* turned off, or not started */
    T5_WIFI_STARTING,     /* powering the C6 and bringing the link up */
    T5_WIFI_IDLE,         /* on, not joined */
    T5_WIFI_CONNECTING,
    T5_WIFI_CONNECTED,    /* joined, with an address */
    T5_WIFI_FAILED,       /* the C6 didn't come up: retried later */
} t5_wifi_state_t;

typedef struct {
    t5_wifi_state_t state;
    bool enabled;
    char ssid[T5_WIFI_SSID_LEN];      /* joined or joining */
    uint8_t ip[4];
    int rssi;
    char c6_version[32];
    bool time_synced;                 /* SNTP has set the clock since the link came up */
    char last_error[64];              /* why the last join failed ("Wrong password"), or "" */
} t5_wifi_status_t;

typedef struct {
    char ssid[T5_WIFI_SSID_LEN];
    int rssi;
    uint8_t channel;
    bool secured;
    bool saved;
} t5_wifi_ap_t;

t5_err_t t5_wifi_init(void);                        /* after NVS and storage; turns on if it was on */
void t5_wifi_status(t5_wifi_status_t *out);
t5_err_t t5_wifi_enable(bool on);                   /* remembered */
t5_err_t t5_wifi_scan(void);                        /* results a few seconds later */
bool t5_wifi_scanning(void);
int t5_wifi_scan_results(t5_wifi_ap_t *out, int max);   /* strongest first */
/* pass NULL: a saved network's password (or open). save: remember it once it works. */
t5_err_t t5_wifi_connect(const char *ssid, const char *pass, bool save);
t5_err_t t5_wifi_disconnect(void);                  /* and no auto-join until the next connect */
t5_err_t t5_wifi_forget(const char *ssid);
int t5_wifi_saved(char (*ssids)[T5_WIFI_SSID_LEN], int max);
const char *t5_wifi_state_name(t5_wifi_state_t s);
