// Bluetooth bridge: the Meshtastic phone app can use the node plugged into the Tab5's USB-A port.
// The Tab5 advertises Meshtastic's Bluetooth service, the way a node does (service, toRadio,
// fromRadio and fromNum characteristics, from the public Meshtastic client API), and passes frames
// both ways: what the phone writes to toRadio goes to the node (mesh_send_raw); every FromRadio the
// node sends is queued for the phone to read from fromRadio, with fromNum notified as they arrive.
// Bench OS's own Mesh app keeps its link to the node meanwhile.
//
// The radio is the C6's: ESP-Hosted carries HCI over SDIO, NimBLE runs here. Off until turned on
// (the Mesh app, or the console's ble command), as it costs memory.
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_hosted_bt_host_stack.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "t5desk/mesh.h"
#include "t5desk/plat.h"

static const char *TAG = "ble";

static const ble_uuid128_t UUID_SVC = BLE_UUID128_INIT(0xfd, 0xea, 0x73, 0xe2, 0xca, 0x5d, 0xa8, 0x9f, 0x1f, 0x46, 0xa8, 0x15, 0x18, 0xb2, 0xa1, 0x6b);   /* 6ba1b218-15a8-461f-9fa8-5dcae273eafd */
static const ble_uuid128_t UUID_TORADIO = BLE_UUID128_INIT(0xe7, 0x01, 0x44, 0x12, 0x66, 0x78, 0xdd, 0xa1, 0xad, 0x4d, 0x9e, 0x12, 0xd2, 0x76, 0x5c, 0xf7);   /* f75c76d2-129e-4dad-a1dd-7866124401e7 */
static const ble_uuid128_t UUID_FROMRADIO = BLE_UUID128_INIT(0x02, 0x00, 0x12, 0xac, 0x42, 0x02, 0x78, 0xb8, 0xed, 0x11, 0x93, 0x49, 0x9e, 0xe6, 0x55, 0x2c);   /* 2c55e69e-4993-11ed-b878-0242ac120002 */
static const ble_uuid128_t UUID_FROMNUM = BLE_UUID128_INIT(0x53, 0x44, 0xe3, 0x47, 0x75, 0xaa, 0x70, 0xa6, 0x66, 0x4f, 0x00, 0xa8, 0x8c, 0xa1, 0x9d, 0xed);   /* ed9da18c-a800-4f66-a670-aa7547e34453 */
static const ble_uuid128_t UUID_FROMRADIO_OLD = BLE_UUID128_INIT(0xd5, 0x54, 0xe4, 0xc5, 0x25, 0xc5, 0x31, 0xa5, 0x55, 0x4a, 0x02, 0xee, 0xc2, 0xbc, 0xa2, 0x8b);   /* 8ba2bcc2-ee02-4a55-a531-c525c5e454d5 */

/* FromRadio frames for the phone: a ring in PSRAM (a node's config dump is a hundred or so) */
#define QLEN 160
#define FRAME_MAX 512
typedef struct { uint16_t n; uint8_t b[FRAME_MAX]; } frame_t;
static frame_t *s_q;
static int s_qh, s_qt;
static frame_t s_cur;                    /* the one being read (a long read comes back for more of it) */
static SemaphoreHandle_t s_mx;
static uint32_t s_fromnum;
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE, s_fromnum_handle;
static uint8_t s_addr_type;
static volatile bool s_on, s_started, s_synced;
static volatile uint32_t s_to_phone, s_from_phone, s_dropped;

static void tap(const uint8_t *pb, size_t n)
{
    if (s_conn == BLE_HS_CONN_HANDLE_NONE || n > FRAME_MAX) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if ((s_qh + 1) % QLEN == s_qt) { s_qt = (s_qt + 1) % QLEN; s_dropped++; }   /* full: the oldest goes */
    s_q[s_qh].n = (uint16_t)n;
    memcpy(s_q[s_qh].b, pb, n);
    s_qh = (s_qh + 1) % QLEN;
    uint32_t num = ++s_fromnum;
    xSemaphoreGive(s_mx);
    struct os_mbuf *om = ble_hs_mbuf_from_flat(&num, sizeof num);
    if (om) ble_gatts_notify_custom(s_conn, s_fromnum_handle, om);
}

static int access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    const ble_uuid_t *u = ctxt->chr->uuid;
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR && !ble_uuid_cmp(u, &UUID_TORADIO.u)) {
        uint8_t b[FRAME_MAX];
        uint16_t n = 0;
        if (OS_MBUF_PKTLEN(ctxt->om) > sizeof b) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        if (ble_hs_mbuf_to_flat(ctxt->om, b, sizeof b, &n) != 0) return BLE_ATT_ERR_UNLIKELY;
        if (n && mesh_send_raw(b, n)) s_from_phone++;
        return 0;
    }
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) return BLE_ATT_ERR_UNLIKELY;
    if (!ble_uuid_cmp(u, &UUID_FROMNUM.u)) {
        uint32_t num = s_fromnum;
        return os_mbuf_append(ctxt->om, &num, sizeof num) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
    }
    /* fromRadio: the next frame (or nothing: the phone stops reading); a read at an offset is the
     * rest of the same frame */
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (ctxt->offset == 0) {
        s_cur.n = 0;
        if (s_qt != s_qh) { s_cur = s_q[s_qt]; s_qt = (s_qt + 1) % QLEN; s_to_phone++; }
    }
    int rc = s_cur.n ? os_mbuf_append(ctxt->om, s_cur.b, s_cur.n) : 0;
    xSemaphoreGive(s_mx);
    return rc ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
}

static const struct ble_gatt_svc_def SVCS[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &UUID_SVC.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            { .uuid = &UUID_TORADIO.u, .access_cb = access, .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP },
            { .uuid = &UUID_FROMRADIO.u, .access_cb = access, .flags = BLE_GATT_CHR_F_READ },
            { .uuid = &UUID_FROMRADIO_OLD.u, .access_cb = access, .flags = BLE_GATT_CHR_F_READ },
            { .uuid = &UUID_FROMNUM.u, .access_cb = access, .val_handle = &s_fromnum_handle,
              .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY },
            { 0 },
        },
    },
    { 0 },
};

static int gap_event(struct ble_gap_event *e, void *arg);
static void advertise(void)
{
    if (!s_on || !s_synced || s_conn != BLE_HS_CONN_HANDLE_NONE) return;
    /* the service in the advertisement (the app looks for it), the name in the scan response */
    struct ble_hs_adv_fields f = { 0 };
    f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    f.uuids128 = (ble_uuid128_t *)&UUID_SVC;
    f.num_uuids128 = 1;
    f.uuids128_is_complete = 1;
    int rc = ble_gap_adv_set_fields(&f);
    struct ble_hs_adv_fields r = { 0 };
    const char *name = ble_svc_gap_device_name();
    r.name = (const uint8_t *)name;
    r.name_len = (uint8_t)strlen(name);
    r.name_is_complete = 1;
    if (!rc) rc = ble_gap_adv_rsp_set_fields(&r);
    struct ble_gap_adv_params p = { .conn_mode = BLE_GAP_CONN_MODE_UND, .disc_mode = BLE_GAP_DISC_MODE_GEN };
    if (!rc) rc = ble_gap_adv_start(s_addr_type, NULL, BLE_HS_FOREVER, &p, gap_event, NULL);
    if (rc && rc != BLE_HS_EALREADY) ESP_LOGW(TAG, "advertising didn't start: %d", rc);
    else ESP_LOGI(TAG, "advertising as \"%s\"", name);
}
static int gap_event(struct ble_gap_event *e, void *arg)
{
    (void)arg;
    switch (e->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (e->connect.status == 0) {
            xSemaphoreTake(s_mx, portMAX_DELAY);
            s_qh = s_qt = 0;                     /* a new phone: it asks for the node's config itself */
            s_cur.n = 0;
            xSemaphoreGive(s_mx);
            s_conn = e->connect.conn_handle;
            ESP_LOGI(TAG, "a phone connected");
        } else advertise();
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        ESP_LOGI(TAG, "the phone disconnected (%d)", e->disconnect.reason);
        advertise();
        return 0;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        return 0;
    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "MTU %d", e->mtu.value);
        return 0;
    default:
        return 0;
    }
}
static void on_sync(void)
{
    if (ble_hs_util_ensure_addr(0) || ble_hs_id_infer_auto(0, &s_addr_type)) { ESP_LOGE(TAG, "no Bluetooth address"); return; }
    s_synced = true;
    ESP_LOGI(TAG, "the C6's Bluetooth is up");
    advertise();
}
static void on_reset(int reason) { s_synced = false; ESP_LOGW(TAG, "Bluetooth reset (%d)", reason); }
static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

bool plat_ble_bridge(bool on, char *err, size_t n)
{
    s_on = on;
    if (!on) {
        if (s_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
        if (s_synced) ble_gap_adv_stop();
        return true;
    }
    if (s_started) { advertise(); return true; }
    if (!s_q) s_q = heap_caps_calloc(QLEN, sizeof *s_q, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_mx) s_mx = xSemaphoreCreateMutex();
    if (!s_q || !s_mx) { snprintf(err, n, "Not enough memory for Bluetooth."); s_on = false; return false; }
    /* The Tab5's C6 runs ESP-Hosted 1.4, which starts its controller by itself and doesn't know
     * 3.x's controller RPCs (they go unanswered): bind the stack to HCI only. */
    esp_hosted_bt_host_stack_cfg_t bt = ESP_HOSTED_BT_HOST_STACK_CONFIG_DEFAULT();
    bt.bring_up_controller = false;
    bt.controller_ready_timeout_ms = 2000;
    esp_err_t e = esp_hosted_bt_host_stack_setup(&bt);
    if (e != ESP_OK) { snprintf(err, n, "The Wi-Fi chip's Bluetooth didn't start (%s).", esp_err_to_name(e)); s_on = false; return false; }
    e = nimble_port_init();
    if (e != ESP_OK) { snprintf(err, n, "Bluetooth didn't start (%s).", esp_err_to_name(e)); s_on = false; return false; }
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set("Bench OS Mesh");
    if (ble_gatts_count_cfg(SVCS) || ble_gatts_add_svcs(SVCS)) { snprintf(err, n, "The Meshtastic service didn't register."); s_on = false; return false; }
    mesh_set_tap(tap);
    nimble_port_freertos_init(host_task);
    s_started = true;
    return true;
}
void plat_ble_bridge_status(plat_ble_status_t *s)
{
    s->on = s_on;
    s->ready = s_synced;
    s->connected = s_conn != BLE_HS_CONN_HANDLE_NONE;
    s->to_phone = s_to_phone;
    s->from_phone = s_from_phone;
    s->dropped = s_dropped;
}
