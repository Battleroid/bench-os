// Camera for the desktop (plat.h): the lifted t5_camera service, started on first use.
// Opening, photos and recording block, so they run on a worker task; results come back to
// the UI task through t5_ui_async.
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "t5_camera/camera.h"
#include "t5_ui/t5_ui.h"
#include "t5desk/plat.h"

enum { OP_OPEN, OP_PHOTO, OP_REC_START, OP_REC_STOP, OP_CLOSE };
typedef struct { int op; char path[160]; plat_cam_done_t done; void *arg; } job_t;
typedef struct { plat_cam_done_t done; void *arg; bool ok; char msg[96]; } reply_t;

static QueueHandle_t s_q;
static t5_camera_t *s_cam;
static bool s_inited;
static lv_obj_t *s_parent, *s_preview;

static void reply_ui(void *p)
{
    reply_t *r = p;
    if (r->done) r->done(r->ok, r->msg, r->arg);
    free(r);
}
static void reply(const job_t *j, bool ok, const char *msg)
{
    reply_t *r = calloc(1, sizeof *r);
    if (!r) return;
    r->done = j->done;
    r->arg = j->arg;
    r->ok = ok;
    snprintf(r->msg, sizeof r->msg, "%s", msg ? msg : "");
    if (t5_ui_async(reply_ui, r) != T5_OK) free(r);
}

static void make_parent_dirs(const char *real)
{
    char b[200];
    snprintf(b, sizeof b, "%s", real);
    for (char *c = b + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(b, 0775); *c = '/'; }
}

static void preview_ui(void *arg)
{
    (void)arg;
    if (s_cam && s_parent && lv_obj_is_valid(s_parent) && !s_preview) {
        s_preview = t5_camera_preview_create(s_cam, s_parent);
        if (s_preview) lv_obj_center(s_preview);
    }
}

static void worker(void *arg)
{
    (void)arg;
    job_t j;
    for (;;) {
        if (xQueueReceive(s_q, &j, portMAX_DELAY) != pdTRUE) continue;
        t5_err_t e = T5_OK;
        char msg[96] = "";
        if (j.op == OP_OPEN) {
            if (!s_inited) { e = t5_camera_init(); s_inited = e == T5_OK; }
            if (e == T5_OK && !s_cam) e = t5_camera_open_rgb(&s_cam);   /* MJPEG video and fast stills */
            /* On a reopen, esp_video's colour correction sometimes carries a matrix value past the
             * ISP's +-4 limit from the last scene and the pipeline won't start (IO); a second try works. */
            for (int tries = 0; e == T5_ERR_IO && !s_cam && tries < 2; tries++) {
                vTaskDelay(pdMS_TO_TICKS(250));
                e = t5_camera_open_rgb(&s_cam);
            }
            if (e == T5_OK) { t5_ui_async(preview_ui, NULL); reply(&j, true, ""); }
            else { snprintf(msg, sizeof msg, "The camera didn't start (%s).", t5_err_str(e)); reply(&j, false, msg); }
            continue;
        }
        if (j.op == OP_CLOSE) {           /* stops a recording first, so the movie is finished */
            if (s_cam && t5_camera_recording(s_cam)) t5_camera_record_stop(s_cam);
            if (s_cam) { t5_camera_close(s_cam); s_cam = NULL; }
            continue;
        }
        if (!s_cam) { reply(&j, false, "The camera isn't open."); continue; }
        char real[200];
        plat_path(j.path, real, sizeof real);
        if (j.op != OP_REC_STOP) make_parent_dirs(real);
        if (j.op == OP_PHOTO) e = t5_camera_photo(s_cam, real, 90);
        else if (j.op == OP_REC_START) e = t5_camera_record_start(s_cam, real, 0);
        else e = t5_camera_record_stop(s_cam);
        if (e != T5_OK) snprintf(msg, sizeof msg, "%s (%s).", j.op == OP_PHOTO ? "The picture wasn't saved" : "Recording failed", t5_err_str(e));
        reply(&j, e == T5_OK, msg);
    }
}

static void submit(int op, const char *path, plat_cam_done_t done, void *arg)
{
    if (!s_q) {
        s_q = xQueueCreate(4, sizeof(job_t));
        xTaskCreatePinnedToCoreWithCaps(worker, "cam.work", 6144, NULL, 5, NULL, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    job_t j = { .op = op, .done = done, .arg = arg };
    if (path) snprintf(j.path, sizeof j.path, "%s", path);
    if (xQueueSend(s_q, &j, 0) != pdTRUE && done) done(false, "The camera is busy.", arg);
}

void plat_camera_open(lv_obj_t *parent, plat_cam_done_t done, void *arg)
{
    s_parent = parent;
    s_preview = NULL;
    submit(OP_OPEN, NULL, done, arg);
}
void plat_camera_close(void)
{
    if (s_preview && lv_obj_is_valid(s_preview)) lv_obj_delete(s_preview);   /* stops the preview */
    s_preview = NULL;
    s_parent = NULL;
    submit(OP_CLOSE, NULL, NULL, NULL);
}
void plat_camera_photo(const char *path, plat_cam_done_t done, void *arg) { submit(OP_PHOTO, path, done, arg); }
void plat_camera_record(const char *path, bool start, plat_cam_done_t done, void *arg) { submit(start ? OP_REC_START : OP_REC_STOP, path, done, arg); }
bool plat_camera_recording(void) { return s_cam && t5_camera_recording(s_cam); }
void plat_camera_status(char *b, size_t n)
{
    t5_camera_stats_t st;
    t5_camera_stats(&st);
    if (st.recording) snprintf(b, n, "%lu fps \xc2\xb7 %lu s \xc2\xb7 %.1f MB", (unsigned long)st.fps, (unsigned long)(st.rec_ms / 1000), st.rec_bytes / 1048576.0);
    else if (st.streaming) snprintf(b, n, "%lu fps \xc2\xb7 %s", (unsigned long)st.preview_fps, st.sensor);
    else snprintf(b, n, "Starting the camera...");
}
