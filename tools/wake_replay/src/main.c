#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_partition.h"
#include "esp_heap_caps.h"
#include "esp_afe_sr_models.h"
#include "esp_afe_sr_iface.h"
#include "esp_wn_models.h"
#include "model_path.h"

typedef struct { char name[32]; uint32_t off, samples; } clip_t;
static srmodel_list_t* models;

static void gain_copy(int16_t* out, const int16_t* in, int n, float g) {
  for (int i = 0; i < n; i++) { float v = in[i] * g; out[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v; }
}

/* mode: 0 = firmware v7.2 AFE config; 1 = + AGC (wakenet); 2 = raw WakeNet; 3 = + AGC (webrtc) */
static void run(const char* name, const int16_t* pcm, int total, float g, int mode, int show) {
  const esp_afe_sr_iface_t* afe = NULL; esp_afe_sr_data_t* data = NULL;
  const esp_wn_iface_t* wn = NULL; model_iface_data_t* md = NULL;
  int feed, fetch = 0;
  char* wname = esp_srmodel_filter(models, ESP_WN_PREFIX, NULL);
  if (mode == 2) {
    wn = esp_wn_handle_from_name(wname); md = wn->create(wname, DET_MODE_90);
    feed = wn->get_samp_chunksize(md);
  } else {
    afe_config_t* cfg = afe_config_init("M", models, AFE_TYPE_SR, AFE_MODE_LOW_COST);
    cfg->aec_init = false; cfg->se_init = false; cfg->vad_init = false;
    cfg->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;
    if (mode == 1) { cfg->agc_init = true; cfg->agc_mode = AFE_AGC_MODE_WAKENET; }
    if (mode == 3) { cfg->agc_init = true; cfg->agc_mode = AFE_AGC_MODE_WEBRTC; cfg->agc_compression_gain_db = 24; cfg->agc_target_level_dbfs = 3; }
    if (show) {
      afe_config_print(cfg);
      printf("CFG agc_init=%d agc_mode=%d comp=%d target=%d ns=%d linear_gain=%.2f wn_mode=%d\n", cfg->agc_init, cfg->agc_mode,
             cfg->agc_compression_gain_db, cfg->agc_target_level_dbfs, cfg->ns_init, cfg->afe_linear_gain, cfg->wakenet_mode);
    }
    afe = esp_afe_handle_from_config(cfg); data = afe->create_from_config(cfg); afe_config_free(cfg);
    feed = afe->get_feed_chunksize(data); fetch = afe->get_fetch_chunksize(data);
    if (show) { afe->print_pipeline(data); printf("CFG feed=%d fetch=%d\n", feed, fetch); }
  }
  int16_t* frame = heap_caps_malloc(feed * 2, MALLOC_CAP_SPIRAM);
  int pending = 0, hits = 0, first = -1, outpeak = 0;
  int tail = 16000;                                   /* one second of silence after the clip */
  for (int pos = 0; pos < total + tail; pos += feed) {
    memset(frame, 0, feed * 2);
    if (pos < total) gain_copy(frame, pcm + pos, total - pos < feed ? total - pos : feed, g);
    int det = 0;
    if (mode == 2) det = wn->detect(md, frame) > 0;
    else {
      afe->feed(data, frame);
      for (pending += feed; pending >= fetch; pending -= fetch) {
        afe_fetch_result_t* r = afe->fetch_with_delay(data, pdMS_TO_TICKS(2000));
        if (!r || r->ret_value == ESP_FAIL) { printf("fetch failed\n"); continue; }
        for (int i = 0; i < r->data_size / 2; i++) { int a = abs(r->data[i]); if (a > outpeak) outpeak = a; }
        if (r->wakeup_state == WAKENET_DETECTED) det = 1;
      }
    }
    if (det) { hits++; if (first < 0) first = pos + feed; }
    vTaskDelay(1);
  }
  printf("RESULT %-16s gain=x%-6.3f %-8s %s hits=%d first=%.2fs outpeak=%d\n", name, g,
         mode == 0 ? "afe" : mode == 1 ? "agc-wn" : mode == 3 ? "agc-rtc" : "wakenet", hits ? "PASS" : "FAIL", hits,
         first < 0 ? -1.0 : first / 16000.0, outpeak);
  free(frame);
  if (data) afe->destroy(data);
  if (md) wn->destroy(md);
}

void app_main(void) {
  const esp_partition_t* mp = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "model");
  const esp_partition_t* cp = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x41, "clips");
  const void *mroot, *croot; esp_partition_mmap_handle_t h1, h2;
  ESP_ERROR_CHECK(esp_partition_mmap(mp, 0, mp->size, ESP_PARTITION_MMAP_DATA, &mroot, &h1));
  ESP_ERROR_CHECK(esp_partition_mmap(cp, 0, cp->size, ESP_PARTITION_MMAP_DATA, &croot, &h2));
  models = srmodel_load(mroot);
  /* clips image: u32 nclips, u32 njobs, clip_t[nclips], {u32 clip, u32 mode, float gain}[njobs], pcm */
  const uint32_t* hdr = croot;
  const clip_t* clips = (const clip_t*)(hdr + 2);
  const struct { uint32_t clip, mode; float gain; }* jobs = (const void*)(clips + hdr[0]);
  int shown = 0;
  for (uint32_t j = 0; j < hdr[1]; j++) {
    const clip_t* c = &clips[jobs[j].clip];
    run(c->name, (const int16_t*)((const uint8_t*)croot + c->off), c->samples, jobs[j].gain, jobs[j].mode, !shown && jobs[j].mode == 0);
    if (jobs[j].mode == 0) shown = 1;
  }
  printf("REPLAY DONE\n");
  while (1) vTaskDelay(1000);
}
