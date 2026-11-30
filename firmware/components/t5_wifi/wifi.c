/* Wi-Fi through the ESP32-C6, a station and a hotspot (see wifi.h). The C6 bring-up (rail, esp_hosted link,
 * then the Wi-Fi driver) and the join settings follow tab5os t5_net/net.c (Apache-2.0). */
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include "esp_event.h"
#include "esp_hosted.h"
#include "esp_hosted_event.h"
#include "esp_hosted_misc.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "nvs.h"
#include "t5_bsp/xpin.h"
#include "t5_core/log.h"
#include "t5_pins/pins.h"
#include "t5_storage/secret.h"
#include "t5_time/t5_time.h"
#include "t5_wifi/wifi.h"

static const char *TAG = "t5.wifi";
#define NVS_NS "t5wifi"
#define NVS_KEY "cfg"
#define CFG_MAGIC 0x57494631u          /* "WIF1" */
#define AP_KEY "ap"
#define AP_MAGIC 0x57415031u           /* "WAP1" */
#define AP_RESCAN_MS 300000            /* hotspot up, not joined: scans take the radio away from its clients, so seldom */
#define POWER_SETTLE_MS 100            /* C6 rail up before the link starts */
#define POWER_OFF_MS 200
#define START_RETRY_MS 15000
#define RESCAN_MS 30000                /* saved networks, none in range: look again */
#define REJOIN_MS 3000                 /* a joined network dropped: try it again after */
#define JOIN_TRIES 3

typedef struct {
    uint32_t magic;
    uint8_t disabled, n, pad[2];
    struct { char ssid[T5_WIFI_SSID_LEN]; char pass[T5_WIFI_PASS_LEN]; } e[T5_WIFI_MAX_SAVED];
} cfg_t;

enum { M_ENABLE, M_SCAN, M_CONNECT, M_DISCONNECT, M_FORGET,
       EV_STA_START, EV_CONNECTED, EV_DISCONNECTED, EV_SCAN_DONE, EV_GOT_IP, EV_LINK_DOWN, EV_SNTP,
       M_AP, EV_AP_START, EV_AP_STOP, EV_AP_JOIN, EV_AP_LEAVE };
typedef struct {
    int type;
    int32_t arg;
    bool save;
    char ssid[T5_WIFI_SSID_LEN];
    char pass[T5_WIFI_PASS_LEN];
    bool has_pass;
    uint8_t ip[4];
} msg_t;

static QueueHandle_t s_q;
static SemaphoreHandle_t s_mtx;
static cfg_t s_cfg;                          /* wifi task only, but for t5_wifi_saved (locked) */
static t5_wifi_status_t s_st;                /* locked */
static t5_wifi_ap_t s_scan[T5_WIFI_MAX_SCAN];
static int s_nscan;
static bool s_scanning, s_scan_auto;
static bool s_hosted_up, s_wifi_up, s_sntp_started;
static esp_netif_t *s_netif, *s_ap_netif;
static t5_wifi_hotspot_t s_ap;               /* locked */
static bool s_ap_powered;                    /* the C6 is on only for the hotspot */
static bool s_auto = true;
static char s_target[T5_WIFI_SSID_LEN];
static char s_pending_pass[T5_WIFI_PASS_LEN];
static bool s_pending_save, s_expect_leave;
static int s_tries;
static uint32_t s_next_start, s_next_scan, s_next_join;

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static bool due(uint32_t at) { return at && (int32_t)(now_ms() - at) >= 0; }
static void lock(void) { xSemaphoreTake(s_mtx, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mtx); }
static void scpy(char *d, size_t cap, const char *s) { snprintf(d, cap, "%s", s ? s : ""); }
static void wipe(void *p, size_t n) { volatile uint8_t *v = p; while (n--) *v++ = 0; }

const char *t5_wifi_state_name(t5_wifi_state_t s)
{
    static const char *const N[] = { "off", "starting", "idle", "connecting", "connected", "failed" };
    return (unsigned)s < sizeof N / sizeof N[0] ? N[s] : "?";
}
static void set_state(t5_wifi_state_t s) { lock(); s_st.state = s; unlock(); }
static void set_error(const char *e) { lock(); scpy(s_st.last_error, sizeof s_st.last_error, e); unlock(); }

/* ---- saved networks, sealed with this chip's key ------------------------------------------ */
static void cfg_save(void)
{
    size_t cap = sizeof s_cfg + T5_SECRET_OVERHEAD, n = 0;
    uint8_t *sealed = malloc(cap);
    if (!sealed) return;
    if (t5_secret_seal(&s_cfg, sizeof s_cfg, sealed, cap, &n) == T5_OK) {
        nvs_handle_t h;
        if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
            if (nvs_set_blob(h, NVS_KEY, sealed, n) == ESP_OK) nvs_commit(h);
            nvs_close(h);
        }
    } else {
        T5_LOGE(TAG, "can't seal the saved networks: not saving");
    }
    wipe(sealed, cap);
    free(sealed);
}
static void cfg_load(void)
{
    memset(&s_cfg, 0, sizeof s_cfg);
    s_cfg.magic = CFG_MAGIC;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    size_t len = 0;
    uint8_t *blob = NULL;
    if (nvs_get_blob(h, NVS_KEY, NULL, &len) == ESP_OK && len) blob = malloc(len);
    if (blob && nvs_get_blob(h, NVS_KEY, blob, &len) != ESP_OK) len = 0;
    nvs_close(h);
    if (!blob) return;
    cfg_t c;
    size_t n = 0;
    if (t5_secret_open(blob, len, &c, sizeof c, &n) == T5_OK && n == sizeof c && c.magic == CFG_MAGIC && c.n <= T5_WIFI_MAX_SAVED)
        s_cfg = c;
    else
        T5_LOGW(TAG, "saved networks don't open: starting with none");
    wipe(&c, sizeof c);
    wipe(blob, len);
    free(blob);
}
static int cfg_find(const char *ssid)
{
    for (int i = 0; i < s_cfg.n; i++) if (!strcmp(s_cfg.e[i].ssid, ssid)) return i;
    return -1;
}
static void cfg_put(const char *ssid, const char *pass)
{
    int i = cfg_find(ssid);
    if (i < 0) {
        if (s_cfg.n == T5_WIFI_MAX_SAVED) {           /* full: drop the oldest */
            memmove(&s_cfg.e[0], &s_cfg.e[1], sizeof s_cfg.e[0] * (T5_WIFI_MAX_SAVED - 1));
            s_cfg.n--;
        }
        i = s_cfg.n++;
    }
    lock();
    scpy(s_cfg.e[i].ssid, sizeof s_cfg.e[i].ssid, ssid);
    scpy(s_cfg.e[i].pass, sizeof s_cfg.e[i].pass, pass);
    unlock();
    cfg_save();
}

/* ---- the hotspot's name and password: made once, the password sealed like saved networks ---- */
static void ap_identity(void)
{
    if (s_ap.ssid[0]) return;
    uint8_t mac[6] = {0};
    esp_efuse_mac_get_default(mac);
    char ssid[T5_WIFI_SSID_LEN], pass[T5_WIFI_PASS_LEN] = "";
    snprintf(ssid, sizeof ssid, "Bench OS %02X%02X", mac[4], mac[5]);
    struct { uint32_t magic; char pass[T5_WIFI_PASS_LEN]; } c = {0};
    nvs_handle_t h;
    size_t len = 0, n = 0;
    uint8_t *blob = NULL;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_blob(h, AP_KEY, NULL, &len) == ESP_OK && len) blob = malloc(len);
        if (blob && nvs_get_blob(h, AP_KEY, blob, &len) != ESP_OK) len = 0;
        nvs_close(h);
    }
    if (blob && t5_secret_open(blob, len, &c, sizeof c, &n) == T5_OK && n == sizeof c && c.magic == AP_MAGIC && strlen(c.pass) >= 8)
        scpy(pass, sizeof pass, c.pass);
    if (blob) { wipe(blob, len); free(blob); }
    if (!pass[0]) {                                   /* the first time: 12 letters and digits, none easy to mix up */
        static const char A[] = "abcdefghjkmnpqrstuvwxyz23456789";
        for (int i = 0; i < 12; i++) pass[i] = A[esp_random() % (sizeof A - 1)];
        pass[12] = 0;
        c.magic = AP_MAGIC;
        scpy(c.pass, sizeof c.pass, pass);
        size_t cap = sizeof c + T5_SECRET_OVERHEAD;
        uint8_t *sealed = malloc(cap);
        if (sealed && t5_secret_seal(&c, sizeof c, sealed, cap, &n) == T5_OK && nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
            if (nvs_set_blob(h, AP_KEY, sealed, n) == ESP_OK) nvs_commit(h);
            nvs_close(h);
        }
        if (sealed) { wipe(sealed, cap); free(sealed); }
    }
    wipe(&c, sizeof c);
    lock();
    scpy(s_ap.ssid, sizeof s_ap.ssid, ssid);
    scpy(s_ap.pass, sizeof s_ap.pass, pass);
    unlock();
    wipe(pass, sizeof pass);
}
/* the AP's settings; the mode must include the AP already */
static bool ap_config(void)
{
    if (!s_ap_netif) s_ap_netif = esp_netif_create_default_wifi_ap();
    ap_identity();
    wifi_config_t wc = {0};
    size_t sl = strlen(s_ap.ssid);
    memcpy(wc.ap.ssid, s_ap.ssid, sl);
    wc.ap.ssid_len = (uint8_t)sl;
    memcpy(wc.ap.password, s_ap.pass, strnlen(s_ap.pass, sizeof wc.ap.password));
    wc.ap.channel = 6;                                /* joined to a network as well: its channel instead */
    wc.ap.max_connection = T5_WIFI_AP_MAX;
    wc.ap.authmode = WIFI_AUTH_WPA2_PSK;
    wc.ap.pmf_cfg.capable = true;
    bool ok = esp_wifi_set_config(WIFI_IF_AP, &wc) == ESP_OK;
    wipe(&wc, sizeof wc);
    if (!ok) T5_LOGE(TAG, "the hotspot's settings were refused");
    return ok;
}

/* ---- IDF events -> the wifi task ------------------------------------------------------------ */
static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    msg_t m = {0};
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_START) m.type = EV_STA_START;
        else if (id == WIFI_EVENT_STA_CONNECTED) m.type = EV_CONNECTED;
        else if (id == WIFI_EVENT_STA_DISCONNECTED) { m.type = EV_DISCONNECTED; m.arg = ((wifi_event_sta_disconnected_t *)data)->reason; }
        else if (id == WIFI_EVENT_SCAN_DONE) m.type = EV_SCAN_DONE;
        else if (id == WIFI_EVENT_AP_START) m.type = EV_AP_START;
        else if (id == WIFI_EVENT_AP_STOP) m.type = EV_AP_STOP;
        else if (id == WIFI_EVENT_AP_STACONNECTED) m.type = EV_AP_JOIN;
        else if (id == WIFI_EVENT_AP_STADISCONNECTED) m.type = EV_AP_LEAVE;
        else return;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        m.type = EV_GOT_IP;
        memcpy(m.ip, &((ip_event_got_ip_t *)data)->ip_info.ip.addr, 4);
    } else if (base == ESP_HOSTED_EVENT && (id == ESP_HOSTED_EVENT_TRANSPORT_DOWN || id == ESP_HOSTED_EVENT_TRANSPORT_FAILURE)) {
        m.type = EV_LINK_DOWN;
    } else {
        return;
    }
    xQueueSend(s_q, &m, 0);
}
static void on_sntp(struct timeval *tv)
{
    msg_t m = { .type = EV_SNTP, .arg = (int32_t)tv->tv_sec };
    xQueueSend(s_q, &m, 0);
}

/* ---- the C6 ------------------------------------------------------------------------------------- */
static void fwversion(void)
{
    esp_hosted_coprocessor_fwver_t v = {0};
    char b[32] = "?";
    if (esp_hosted_get_coprocessor_fwversion(&v) == ESP_OK)
        snprintf(b, sizeof b, "%lu.%lu.%lu", (unsigned long)v.major1, (unsigned long)v.minor1, (unsigned long)v.patch1);
    lock();
    scpy(s_st.c6_version, sizeof s_st.c6_version, b);
    unlock();
}
static void power_down(void)
{
    if (s_wifi_up) { esp_wifi_stop(); esp_wifi_deinit(); s_wifi_up = false; }
    if (s_hosted_up) { esp_hosted_deinit(); s_hosted_up = false; }
    t5_xpin_output(T5_XP_WLAN_PWR_EN, false);
    s_scanning = false;
    lock();
    memset(s_st.ip, 0, sizeof s_st.ip);
    s_st.ssid[0] = 0;
    s_st.rssi = 0;
    s_st.time_synced = false;
    s_ap.up = false;
    s_ap.clients = 0;
    memset(s_ap.ip, 0, sizeof s_ap.ip);
    unlock();
}
static void start_scan(bool for_auto)
{
    if (!s_wifi_up || s_scanning) return;
    wifi_scan_config_t sc = { .show_hidden = false };
    if (esp_wifi_scan_start(&sc, false) == ESP_OK) { s_scanning = true; s_scan_auto = for_auto; }
}
static bool power_up(void)
{
    set_state(T5_WIFI_STARTING);
    uint32_t t0 = now_ms();
    t5_xpin_output(T5_XP_WLAN_PWR_EN, true);
    vTaskDelay(pdMS_TO_TICKS(POWER_SETTLE_MS));
    if (!s_hosted_up) {
        if (esp_hosted_init() != 0 || esp_hosted_connect_to_slave() != 0) {
            T5_LOGE(TAG, "C6 link did not come up");
            esp_hosted_deinit();
            return false;
        }
        s_hosted_up = true;
    }
    if (!s_wifi_up) {
        if (!s_netif) s_netif = esp_netif_create_default_wifi_sta();
        wifi_init_config_t wc = WIFI_INIT_CONFIG_DEFAULT();
        if (esp_wifi_init(&wc) != ESP_OK) return false;
        esp_wifi_set_storage(WIFI_STORAGE_RAM);       /* passwords live in our sealed NVS, not the C6's */
        esp_wifi_set_mode(s_ap.on ? WIFI_MODE_APSTA : WIFI_MODE_STA);
        if (s_ap.on) ap_config();
        if (esp_wifi_start() != ESP_OK) { esp_wifi_deinit(); return false; }
        s_wifi_up = true;
    }
    fwversion();
    T5_LOGI(TAG, "C6 up in %u ms, firmware %s", (unsigned)(now_ms() - t0), s_st.c6_version);
    set_state(T5_WIFI_IDLE);
    if (s_auto && s_cfg.n) start_scan(true);
    return true;
}
static void start(void)
{
    s_next_start = 0;
    if (!power_up()) {
        power_down();
        set_state(T5_WIFI_FAILED);
        s_next_start = now_ms() + START_RETRY_MS;
    }
}

/* ---- joining -------------------------------------------------------------------------------------- */
static void join(const char *ssid, const char *pass)
{
    if (!s_wifi_up) return;
    wifi_config_t wc = {0};
    memcpy(wc.sta.ssid, ssid, strnlen(ssid, sizeof wc.sta.ssid));
    memcpy(wc.sta.password, pass, strnlen(pass, sizeof wc.sta.password));
    /* with a password, never settle for an open network of the same name */
    wc.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    wc.sta.pmf_cfg.capable = true;
    wc.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    wc.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    wc.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    t5_wifi_state_t st = s_st.state;
    if (st == T5_WIFI_CONNECTED || st == T5_WIFI_CONNECTING) { s_expect_leave = true; esp_wifi_disconnect(); }
    bool ok = esp_wifi_set_config(WIFI_IF_STA, &wc) == ESP_OK && esp_wifi_connect() == ESP_OK;
    wipe(&wc, sizeof wc);
    if (!ok) { T5_LOGE(TAG, "joining '%s' could not start", ssid); return; }
    scpy(s_target, sizeof s_target, ssid);
    lock();
    scpy(s_st.ssid, sizeof s_st.ssid, ssid);
    s_st.last_error[0] = 0;
    unlock();
    set_state(T5_WIFI_CONNECTING);
    T5_LOGI(TAG, "joining '%s'", ssid);          /* never the password */
}
static void join_saved(int i)
{
    s_pending_save = false;
    join(s_cfg.e[i].ssid, s_cfg.e[i].pass);
}
/* the strongest saved network in the last scan */
static void auto_pick(void)
{
    if (!s_auto || s_st.state == T5_WIFI_CONNECTED || s_st.state == T5_WIFI_CONNECTING) return;
    for (int i = 0; i < s_nscan; i++) {
        int k = cfg_find(s_scan[i].ssid);
        if (k >= 0) { s_tries = 0; join_saved(k); return; }
    }
    if (s_cfg.n) s_next_scan = now_ms() + RESCAN_MS;
}
static int by_rssi(const void *a, const void *b) { return ((const t5_wifi_ap_t *)b)->rssi - ((const t5_wifi_ap_t *)a)->rssi; }
static void on_scan_done(void)
{
    s_scanning = false;
    uint16_t n = T5_WIFI_MAX_SCAN;
    wifi_ap_record_t *rec = calloc(n, sizeof *rec);
    if (!rec) return;
    if (esp_wifi_scan_get_ap_records(&n, rec) != ESP_OK) n = 0;
    t5_wifi_ap_t tmp[T5_WIFI_MAX_SCAN];
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (!rec[i].ssid[0]) continue;
        bool dup = false;                              /* one row per name: the strongest */
        for (int j = 0; j < k; j++) if (!strcmp(tmp[j].ssid, (char *)rec[i].ssid)) { dup = true; if (rec[i].rssi > tmp[j].rssi) tmp[j].rssi = rec[i].rssi; }
        if (dup) continue;
        t5_wifi_ap_t *a = &tmp[k++];
        memset(a, 0, sizeof *a);
        memcpy(a->ssid, rec[i].ssid, sizeof a->ssid - 1);
        a->rssi = rec[i].rssi;
        a->channel = rec[i].primary;
        a->secured = rec[i].authmode != WIFI_AUTH_OPEN && rec[i].authmode != WIFI_AUTH_OWE;
        a->saved = cfg_find(a->ssid) >= 0;
    }
    free(rec);
    qsort(tmp, k, sizeof tmp[0], by_rssi);
    lock();
    memcpy(s_scan, tmp, sizeof tmp[0] * k);
    s_nscan = k;
    unlock();
    if (s_scan_auto) auto_pick();
}
static const char *reason_text(int r)
{
    switch (r) {
    case WIFI_REASON_AUTH_FAIL: case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT: case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE: return "Wrong password";
    case WIFI_REASON_NO_AP_FOUND: case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD: case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD: return "Network not found";
    case WIFI_REASON_ASSOC_FAIL: case WIFI_REASON_AUTH_EXPIRE: return "The network didn't answer";
    default: return "Disconnected";
    }
}
static void on_disconnected(int reason)
{
    bool was_up = s_st.state == T5_WIFI_CONNECTED;
    lock();
    memset(s_st.ip, 0, sizeof s_st.ip);
    s_st.rssi = 0;
    unlock();
    if (s_expect_leave) { s_expect_leave = false; return; }      /* our own leave before a new join */
    T5_LOGW(TAG, "'%s' left: reason %d", s_target, reason);
    bool wrong_pw = !strcmp(reason_text(reason), "Wrong password");
    if (!was_up) set_error(reason_text(reason));
    set_state(T5_WIFI_IDLE);
    if (s_pending_save && (wrong_pw || ++s_tries >= JOIN_TRIES)) {   /* a new network that doesn't work */
        s_pending_save = false;
        wipe(s_pending_pass, sizeof s_pending_pass);
        s_target[0] = 0;
        return;
    }
    if (s_auto && s_target[0] && cfg_find(s_target) >= 0 && !wrong_pw && s_tries < JOIN_TRIES) {
        if (!was_up) s_tries++;
        s_next_join = now_ms() + REJOIN_MS;
    } else if (s_auto && s_cfg.n) {
        s_next_scan = now_ms() + (was_up ? REJOIN_MS : RESCAN_MS);
    }
}
static void on_got_ip(const msg_t *m)
{
    wifi_ap_record_t ap = {0};
    bool have = esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
    lock();
    memcpy(s_st.ip, m->ip, 4);
    s_st.rssi = have ? ap.rssi : 0;
    s_st.last_error[0] = 0;
    unlock();
    set_state(T5_WIFI_CONNECTED);
    s_tries = 0;
    T5_LOGI(TAG, "joined '%s', %u.%u.%u.%u", s_target, m->ip[0], m->ip[1], m->ip[2], m->ip[3]);
    if (s_pending_save) {
        cfg_put(s_target, s_pending_pass);
        s_pending_save = false;
    }
    wipe(s_pending_pass, sizeof s_pending_pass);
    if (!s_sntp_started) {
        esp_sntp_config_t sc = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
        sc.sync_cb = on_sntp;
        s_sntp_started = esp_netif_sntp_init(&sc) == ESP_OK;
    } else {
        esp_netif_sntp_start();
    }
}

static void handle(msg_t *m)
{
    switch (m->type) {
    case M_ENABLE:
        if (m->arg && !s_hosted_up) { s_auto = true; start(); }
        else if (m->arg && !s_auto) { s_auto = true; s_ap_powered = false; if (s_cfg.n) start_scan(true); }   /* up for the hotspot only, till now */
        else if (!m->arg) { power_down(); set_state(T5_WIFI_OFF); s_next_start = s_next_scan = s_next_join = 0; lock(); s_ap.on = false; unlock(); s_ap_powered = false; }
        if ((bool)m->arg == (bool)s_cfg.disabled) { s_cfg.disabled = !m->arg; cfg_save(); }
        lock(); s_st.enabled = m->arg; unlock();
        break;
    case M_SCAN:                                  /* also wakes a C6 left off for lack of saved networks */
        s_ap_powered = false;
        if (!s_hosted_up && !s_cfg.disabled) start();
        if (s_wifi_up) start_scan(false);
        break;
    case M_CONNECT: {
        s_auto = true;
        s_ap_powered = false;
        s_tries = 0;
        const char *pass;
        int i = cfg_find(m->ssid);
        if (m->has_pass) pass = m->pass;
        else pass = i >= 0 ? s_cfg.e[i].pass : "";
        s_pending_save = m->save && (i < 0 || m->has_pass);
        if (s_pending_save) scpy(s_pending_pass, sizeof s_pending_pass, pass);
        join(m->ssid, pass);
        break;
    }
    case M_DISCONNECT:
        s_auto = false;
        s_next_join = s_next_scan = 0;
        if (s_wifi_up) { s_expect_leave = true; esp_wifi_disconnect(); }
        lock(); memset(s_st.ip, 0, 4); s_st.ssid[0] = 0; unlock();
        s_target[0] = 0;
        if (s_hosted_up) set_state(T5_WIFI_IDLE);
        break;
    case M_FORGET: {
        int i = cfg_find(m->ssid);
        if (i >= 0) {
            lock();
            memmove(&s_cfg.e[i], &s_cfg.e[i + 1], sizeof s_cfg.e[0] * (s_cfg.n - i - 1));
            s_cfg.n--;
            wipe(&s_cfg.e[s_cfg.n], sizeof s_cfg.e[0]);
            for (int k = 0; k < s_nscan; k++) if (!strcmp(s_scan[k].ssid, m->ssid)) s_scan[k].saved = false;
            unlock();
            cfg_save();
        }
        if (!strcmp(s_target, m->ssid) && s_wifi_up) {
            s_expect_leave = true;
            esp_wifi_disconnect();
            s_target[0] = 0;
            lock(); memset(s_st.ip, 0, 4); s_st.ssid[0] = 0; unlock();
            set_state(T5_WIFI_IDLE);
        }
        break;
    }
    case EV_DISCONNECTED: on_disconnected(m->arg); break;
    case EV_SCAN_DONE: on_scan_done(); break;
    case EV_GOT_IP: on_got_ip(m); break;
    case EV_LINK_DOWN:
        if (s_hosted_up) {
            T5_LOGW(TAG, "C6 link down: restarting it");
            power_down();
            vTaskDelay(pdMS_TO_TICKS(POWER_OFF_MS));
            if (!s_cfg.disabled || s_ap.on) start();            /* the hotspot comes back with it */
        }
        break;
    case M_AP:
        if (m->arg && !s_ap.on) {
            lock(); s_ap.on = true; unlock();
            if (!s_hosted_up) {
                s_ap_powered = true;
                s_auto = !s_cfg.disabled;
                start();                                        /* power_up starts the AP too */
            } else if (s_wifi_up) {
                if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK || !ap_config()) T5_LOGE(TAG, "the hotspot didn't start");
            }
        } else if (!m->arg && s_ap.on) {
            lock(); s_ap.on = false; unlock();
            t5_wifi_state_t st = s_st.state;
            if (s_ap_powered && st != T5_WIFI_CONNECTED && st != T5_WIFI_CONNECTING) {
                power_down();                                   /* it was on only for the hotspot */
                set_state(T5_WIFI_OFF);
                s_next_start = s_next_scan = s_next_join = 0;
            } else if (s_wifi_up) {
                esp_wifi_set_mode(WIFI_MODE_STA);
                lock(); s_ap.up = false; s_ap.clients = 0; memset(s_ap.ip, 0, 4); unlock();
                if (s_auto && s_cfg.n && st == T5_WIFI_IDLE) s_next_scan = now_ms() + 1000;
            }
            s_ap_powered = false;
        }
        break;
    case EV_AP_START: {
        esp_netif_ip_info_t ip = {0};
        if (s_ap_netif) esp_netif_get_ip_info(s_ap_netif, &ip);
        lock(); s_ap.up = true; memcpy(s_ap.ip, &ip.ip.addr, 4); unlock();
        T5_LOGI(TAG, "hotspot '%s' up, %u.%u.%u.%u", s_ap.ssid, s_ap.ip[0], s_ap.ip[1], s_ap.ip[2], s_ap.ip[3]);   /* never the password */
        break;
    }
    case EV_AP_STOP: lock(); s_ap.up = false; s_ap.clients = 0; unlock(); break;
    case EV_AP_JOIN: lock(); if (s_ap.clients < T5_WIFI_AP_MAX) s_ap.clients++; unlock(); break;
    case EV_AP_LEAVE: lock(); if (s_ap.clients > 0) s_ap.clients--; unlock(); break;
    case EV_SNTP:
        if (m->arg > 1700000000) {
            t5_time_set((time_t)m->arg, T5_TIME_SRC_NTP);
            lock(); s_st.time_synced = true; unlock();
            T5_LOGI(TAG, "clock set from the network");
        }
        break;
    default: break;
    }
    wipe(m->pass, sizeof m->pass);
}

static void wifi_task(void *arg)
{
    (void)arg;
    /* The C6 costs internal RAM: power it only when there's a network to join; the Network
     * panel's scan starts it otherwise. */
    if (!s_cfg.disabled && s_cfg.n) start();
    for (;;) {
        msg_t m;
        if (xQueueReceive(s_q, &m, pdMS_TO_TICKS(1000)) == pdTRUE) handle(&m);
        if (due(s_next_start) && (!s_cfg.disabled || s_ap.on) && !s_hosted_up) start();
        if (due(s_next_join)) {
            s_next_join = 0;
            int i = cfg_find(s_target);
            if (i >= 0 && s_st.state == T5_WIFI_IDLE) join_saved(i);
        }
        if (due(s_next_scan)) {
            s_next_scan = 0;
            static uint32_t ap_scanned;                          /* the hotspot's clients lose the radio while it scans */
            if (s_st.state == T5_WIFI_IDLE && s_ap.up && ap_scanned && now_ms() - ap_scanned < AP_RESCAN_MS)
                s_next_scan = ap_scanned + AP_RESCAN_MS;
            else if (s_st.state == T5_WIFI_IDLE) { if (s_ap.up) ap_scanned = now_ms(); start_scan(true); }
        }
        if (s_st.state == T5_WIFI_CONNECTED) {              /* signal strength, now and then */
            static uint32_t next_rssi;
            if (due(next_rssi) || !next_rssi) {
                wifi_ap_record_t ap;
                if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) { lock(); s_st.rssi = ap.rssi; unlock(); }
                next_rssi = now_ms() + 5000;
            }
        }
    }
}

/* ---- API ---------------------------------------------------------------------------------------- */
t5_err_t t5_wifi_init(void)
{
    if (s_q) return T5_OK;
    s_mtx = xSemaphoreCreateMutex();
    s_q = xQueueCreate(12, sizeof(msg_t));
    if (!s_mtx || !s_q) return T5_ERR_NO_MEM;
    cfg_load();
    s_st.enabled = !s_cfg.disabled;
    s_st.state = T5_WIFI_OFF;
    if (esp_netif_init() != ESP_OK) return T5_ERR_FAIL;
    esp_err_t e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return T5_ERR_FAIL;
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
    esp_event_handler_register(ESP_HOSTED_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    T5_LOGI(TAG, "%d saved network(s), Wi-Fi %s", s_cfg.n, s_cfg.disabled ? "off" : "on");
    /* stack in PSRAM: with XIP from PSRAM, flash writes (NVS) don't need an internal stack */
    return xTaskCreatePinnedToCoreWithCaps(wifi_task, "t5_wifi", 6144, NULL, 5, NULL, 0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS ? T5_OK : T5_ERR_NO_MEM;
}
void t5_wifi_status(t5_wifi_status_t *out)
{
    if (!s_mtx) { memset(out, 0, sizeof *out); return; }
    lock(); *out = s_st; unlock();
}
static t5_err_t post(msg_t *m)
{
    if (!s_q) return T5_ERR_STATE;
    t5_err_t e = xQueueSend(s_q, m, pdMS_TO_TICKS(200)) == pdTRUE ? T5_OK : T5_ERR_BUSY;
    wipe(m->pass, sizeof m->pass);
    return e;
}
t5_err_t t5_wifi_enable(bool on) { msg_t m = { .type = M_ENABLE, .arg = on }; return post(&m); }
t5_err_t t5_wifi_scan(void) { msg_t m = { .type = M_SCAN }; return post(&m); }
bool t5_wifi_scanning(void) { return s_scanning; }
int t5_wifi_scan_results(t5_wifi_ap_t *out, int max)
{
    if (!s_mtx) return 0;
    lock();
    int n = s_nscan < max ? s_nscan : max;
    memcpy(out, s_scan, sizeof *out * n);
    unlock();
    return n;
}
t5_err_t t5_wifi_connect(const char *ssid, const char *pass, bool save)
{
    if (!ssid || !ssid[0]) return T5_ERR_INVALID_ARG;
    msg_t m = { .type = M_CONNECT, .save = save, .has_pass = pass != NULL };
    scpy(m.ssid, sizeof m.ssid, ssid);
    if (pass) scpy(m.pass, sizeof m.pass, pass);
    return post(&m);
}
t5_err_t t5_wifi_disconnect(void) { msg_t m = { .type = M_DISCONNECT }; return post(&m); }
t5_err_t t5_wifi_forget(const char *ssid)
{
    msg_t m = { .type = M_FORGET };
    scpy(m.ssid, sizeof m.ssid, ssid);
    return post(&m);
}
int t5_wifi_saved(char (*ssids)[T5_WIFI_SSID_LEN], int max)
{
    if (!s_mtx) return 0;
    lock();
    int n = s_cfg.n < max ? s_cfg.n : max;
    for (int i = 0; i < n; i++) scpy(ssids[i], T5_WIFI_SSID_LEN, s_cfg.e[i].ssid);
    unlock();
    return n;
}
t5_err_t t5_wifi_hotspot(bool on) { msg_t m = { .type = M_AP, .arg = on }; return post(&m); }
void t5_wifi_hotspot_status(t5_wifi_hotspot_t *out)
{
    if (!s_mtx) { memset(out, 0, sizeof *out); return; }
    lock(); *out = s_ap; unlock();
}
