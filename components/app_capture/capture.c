#include "capture.h"
#include "bsp/audio.h"
#include "esp_iris.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "history.h"
#include "toolmap.h"
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N WM_HOP
#define TEST_BLOCKS WM_BLOCKS
#define SERVICE 100
#define WMB_CAP (1024u * 1024u)
#include "esp_heap_caps.h"
#include "gate.h"
#include "link.h"
#include "spectrum.h"

typedef enum { IDLE, PREVIEW, TEST, TEST_GATE, AUTOMATIC } mode_t_wm;
static gate_t *gate;
static struct {
  int16_t stereo[2 * N];
  atomic_int blocks, request;
  atomic_bool preview, ready, automatic, full;
  portMUX_TYPE lock;
  wm_audio_t ui;
  wm_spectrum_t ring[WM_BLOCKS], frame;
  wm_fft_t *fft;
  wm_second_t summary, complete;
  uint8_t *wmb;
  atomic_uint bytes;
  int16_t stats[TEST_BLOCKS][6];
  int64_t begin, end;
  TaskHandle_t worker;
} mic = {.lock = portMUX_INITIALIZER_UNLOCKED};

bool capture_discover(void) { return link_discover(); }
bool capture_configure(const wm_settings_t *value) {
  return link_configure(value);
}
void capture_snapshot(wm_metrics_t *out) {
  link_snapshot(out);
  portENTER_CRITICAL(&mic.lock);
  out->audio = mic.ui;
  portEXIT_CRITICAL(&mic.lock);
  out->audio.ready = mic.ready;
  out->audio.fault = !gate || !mic.worker || mic.blocks < 0;
  out->audio.testing = mic.request != IDLE;
  out->audio.events = gate ? gate->events : 0;
  out->audio.recorded_blocks = gate ? gate->saved : 0;
  out->audio.spectrum_full = mic.full;
  unsigned usage = mic.bytes * 100 / WMB_CAP;
  if (out->usage < usage)
    out->usage = usage;
}
bool capture_spectrum(uint32_t session, uint32_t index, wm_spectrum_t *f) {
  if (!f || !index)
    return false;
  portENTER_CRITICAL(&mic.lock);
  bool ok = mic.ui.session == session && index <= mic.ui.frames &&
            mic.ui.frames - index < WM_BLOCKS;
  if (ok)
    *f = mic.ring[(index - 1) % WM_BLOCKS];
  portEXIT_CRITICAL(&mic.lock);
  return ok;
}
void capture_preview(bool enable) {
  mic.preview = enable;
  if (enable && mic.ready)
    xTaskNotifyGive(mic.worker);
}
static bool start_test(bool meter_only) {
  if (!mic.ready || mic.blocks < 0 || link_active() || mic.automatic ||
      wm_history_recording())
    return false;
  int prev = IDLE;
  if (!atomic_compare_exchange_strong(&mic.request, &prev,
                                      meter_only ? TEST : TEST_GATE))
    return false;
  xTaskNotifyGive(mic.worker);
  return true;
}

static void start_window(void) {
  mic.fft->primed = false;
  portENTER_CRITICAL(&mic.lock);
  uint32_t session = mic.ui.session + 1;
  memset(&mic.ui, 0, sizeof mic.ui);
  mic.ui.session = session;
  portEXIT_CRITICAL(&mic.lock);
}
static void publish(int16_t db, unsigned clipped, bool have_frame,
                    bool preview) {
  portENTER_CRITICAL(&mic.lock);
  if (!mic.ui.blocks || db > mic.ui.peak10)
    mic.ui.peak10 = db;
  mic.ui.level10[mic.ui.blocks++ % WM_BLOCKS] = db;
  mic.ui.clipped += clipped;
  mic.ui.listening = true;
  mic.ui.preview = preview;
  if (have_frame) {
    mic.frame.index = ++mic.ui.frames;
    mic.ring[(mic.frame.index - 1) % WM_BLOCKS] = mic.frame;
  }
  portEXIT_CRITICAL(&mic.lock);
}
static void archive(const wm_second_t *s) {
  unsigned n = mic.bytes;
  if (!s->count)
    return;
  if (!mic.wmb || n + sizeof *s > WMB_CAP) {
    mic.full = true;
    return;
  }
  memcpy(mic.wmb + n, s, sizeof *s);
  mic.bytes = n + sizeof *s;
}
static void measure(int16_t *row) {
  for (int ch = 0; ch < 2; ch++) {
    int peak = 0, clipped = 0, sum = 0;
    int64_t energy = 0;
    for (int i = 0; i < N; i++) {
      int x = mic.stereo[2 * i + ch];
      sum += x;
      energy += x * x;
      if (abs(x) > peak)
        peak = abs(x);
      clipped += abs(x) >= 32767;
    }
    row[ch] = lround(100 * log10(fmax(1., (double)energy / N) / 1073741824.));
    row[ch + 2] = peak > 32767 ? 32767 : peak;
    if (ch == 0) {
      row[4] = sum / N;
      row[5] = clipped;
    }
  }
}
static bool read_block(esp_codec_dev_handle_t dev) {
  if (!esp_codec_dev_read(dev, mic.stereo, sizeof mic.stereo))
    return true;
  mic.ready = false;
  mic.blocks = -2;
  mic.request = IDLE;
  return false;
}
static void audio_task(void *unused) {
  esp_codec_dev_handle_t dev = bsp_audio_codec_microphone_init();
  esp_codec_dev_sample_info_t cfg = {
      .sample_rate = WM_RATE, .bits_per_sample = 16, .channel = 2};
  if (!dev || esp_codec_dev_open(dev, &cfg) ||
      esp_codec_dev_set_in_gain(dev, 30.f)) {
    mic.blocks = -1;
    vTaskDelete(NULL);
    return;
  }
  wm_fft_init(mic.fft);
  mic.ready = true;
  mode_t_wm mode = IDLE;
  unsigned count = 0;
  int64_t last = 0;
  uint32_t center = 0, batch = 0;
  while (mic.ready) {
    wm_recorder_t rec = wm_record_snapshot();
    bool auto_run = rec.state == REC_RUNNING;
    int req = mic.request;
    mode_t_wm next = auto_run      ? AUTOMATIC
                     : req         ? (mode_t_wm)req
                     : mic.preview ? PREVIEW
                                   : IDLE;
    if (auto_run && req) {
      mic.request = IDLE;
      mic.blocks = 0;
    }
    if (mode != next || (auto_run && batch != rec.serial)) {
      batch = rec.serial;
      if (mode == AUTOMATIC) {
        archive(&mic.summary);
        mic.summary.count = 0;
      }
      if (mode == IDLE) {
        /* Discard stale DMA buffers on wake, never while a cut is running. */
        for (int i = 0; i < 5 && mic.ready; i++)
          read_block(dev);
        if (!mic.ready)
          break;
      }
      mode = next;
      count = 0;
      last = 0;
      mic.automatic = mode == AUTOMATIC;
      if (mode == IDLE) {
        portENTER_CRITICAL(&mic.lock);
        mic.ui.listening = false;
        mic.ui.preview = false;
        portEXIT_CRITICAL(&mic.lock);
      } else {
        if (mode == TEST || mode == TEST_GATE)
          mic.blocks = 0;
        start_window();
        gate->count = gate->post = gate->run = 0;
      }
    }
    if (mode == IDLE) {
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(150));
      continue;
    }
    bool testing = mode == TEST || mode == TEST_GATE;
    if (testing && !count)
      mic.begin = esp_timer_get_time();
    if (!read_block(dev))
      break;
    int64_t now = esp_timer_get_time();
    if (last && now - last > 180000) {
      start_window();
      gate->count = gate->post = gate->run = 0;
    }
    last = now;
    /* Elapsed time uses the telemetry clock, not a nominal audio clock.
       The current 2048-point window starts in the previous 100 ms block. */
    uint32_t received = link_elapsed_ms();
    if (mode == AUTOMATIC) {
      /* End may have been tapped during a blocking codec read. Discard
       * any window spanning a session boundary, including event PCM. */
      wm_recorder_t latest = wm_record_snapshot();
      if (latest.state != REC_RUNNING || latest.serial != batch)
        continue;
    }
    if (mode == AUTOMATIC || mode == TEST_GATE)
      push_audio(gate, mic.stereo, now);
    int16_t row[6];
    measure(row);
    int64_t start = esp_timer_get_time();
    bool have = wm_fft_push(mic.fft, mic.stereo, &mic.frame);
    if (have) {
      mic.frame.cost_us = esp_timer_get_time() - start;
      mic.frame.center_ms = center;
      if (mode == AUTOMATIC) {
        wm_map_fft(&mic.frame);
        wm_history_audio(&mic.frame);
      }

      if (mode == AUTOMATIC &&
          wm_second_add(&mic.summary, &mic.frame, &mic.complete))
        archive(&mic.complete);
    }
    center = received >= 36 ? received - 36 : 0;
    publish(row[0], row[5], have, mode == PREVIEW);
    if (testing) {
      memcpy(mic.stats[count], row, sizeof row);
      mic.end = now;
      mic.blocks = ++count;
      if (count == TEST_BLOCKS)
        mic.request = IDLE;
    }
  }
  archive(&mic.summary);
  mic.ready = false;
  mic.automatic = false;
  vTaskDelete(NULL);
}
static esp_err_t rpc(const esp_iris_rpc_request_t *req, uint8_t *out,
                     size_t cap, size_t *size, void *ctx) {
  if (req->method_id == 4) {
    const uint8_t *p = req->payload;
    size_t n = req->payload_size;
    if (!n)
      return ESP_ERR_INVALID_ARG;
    portENTER_CRITICAL(&mic.lock);
    unsigned frames = mic.ui.frames, session = mic.ui.session;
    portEXIT_CRITICAL(&mic.lock);
    if (p[0] == 5 && n == 9) {
      uint32_t expected, first;
      memcpy(&expected, p + 1, 4);
      memcpy(&first, p + 5, 4);
      if (!first || first > frames || expected != session)
        return ESP_ERR_INVALID_ARG;
      *size = 0;
      wm_spectrum_t f;
      for (unsigned i = 0;
           i < 8 && first + i <= frames && *size + sizeof f <= cap; i++) {
        if (!capture_spectrum(expected, first + i, &f))
          return ESP_ERR_INVALID_STATE;
        memcpy(out + *size, &f, sizeof f);
        *size += sizeof f;
      }
      return ESP_OK;
    }
    if (p[0] == 6 && n == 5) {
      uint32_t offset;
      memcpy(&offset, p + 1, 4);
      unsigned end = mic.bytes;
      if (offset >= end)
        return ESP_ERR_INVALID_ARG;
      if (cap > 960)
        cap = 960;
      *size = cap > end - offset ? end - offset : cap;
      memcpy(out, mic.wmb + offset, *size);
      return ESP_OK;
    }
    /* Meter-only diagnostics leave the event clip intact. Require an idle
     * preview so the completed spectrum stays available for readback. */
    if (n == 1 && p[0] == 10) {
      if (!cap)
        return ESP_ERR_INVALID_SIZE;
      if (mic.preview || !start_test(true))
        return ESP_ERR_INVALID_STATE;
      out[0] = p[0];
      *size = 1;
      return ESP_OK;
    }
    if (n == 1 && (p[0] == 7 || p[0] == 9)) {
      int length = p[0] == 7 ? wm_history_status((char *)out, cap)
                             : link_preferences((char *)out, cap);
      if (length < 0 || length >= cap)
        return ESP_ERR_INVALID_SIZE;
      *size = length;
      return ESP_OK;
    }
    if (p[0] == 0) {
      int a = link_status((char *)out, cap);
      if (a < 0 || a >= cap)
        return ESP_ERR_INVALID_SIZE;
      int b = snprintf((char *)out + a, cap - a,
                       " events=%d pcm=%d wmb=%u frames=%u session=%u full=%d",
                       gate->events, gate->saved * N * 2, (unsigned)mic.bytes,
                       frames, session, (int)mic.full);
      if (b < 0 || a + b >= cap)
        return ESP_ERR_INVALID_SIZE;
      *size = a + b;
    } else if (p[0] == 1) {
      int r = link_replay(p + 1, n - 1);
      if (r < 0 || cap < 4)
        return ESP_ERR_INVALID_ARG;
      memcpy(out, &r, 4);
      *size = 4;
    } else if (n == 5 && p[0] >= 2 && p[0] <= 4) {
      uint32_t offset;
      memcpy(&offset, p + 1, 4);
      if (cap > 960)
        cap = 960;
      if (p[0] == 4) {
        unsigned end = gate->saved * N * 2;
        if (offset >= end)
          return ESP_ERR_INVALID_ARG;
        *size = cap > end - offset ? end - offset : cap;
        memcpy(out, (uint8_t *)gate->clip + offset, *size);
      } else
        *size = link_read(p[0] - 2, offset, out, cap);
    } else
      return ESP_ERR_INVALID_ARG;
    return ESP_OK;
  }
  if (req->method_id == 1)
    start_test(false);
  int n = mic.blocks;
  if (req->method_id == 3 && n == TEST_BLOCKS && mic.request == IDLE) {
    if (cap < sizeof mic.stats)
      return ESP_ERR_INVALID_SIZE;
    *size = sizeof mic.stats;
    memcpy(out, mic.stats, *size);
  } else {
    int len = snprintf((char *)out, cap, "blocks=%d us=%lld", n,
                       n == TEST_BLOCKS ? mic.end - mic.begin : 0LL);
    if (len < 0 || len >= cap)
      return ESP_ERR_INVALID_SIZE;
    *size = len;
  }
  return ESP_OK;
}
void capture_start(const app_config_wifi_t *wifi) {
  wm_map_init();
  link_start(wifi);
  wm_history_start();
  gate = heap_caps_calloc(1, sizeof *gate, MALLOC_CAP_SPIRAM);
  mic.fft = heap_caps_calloc(1, sizeof *mic.fft, MALLOC_CAP_SPIRAM);
  if (!gate || !mic.fft)
    return;
  mic.wmb = heap_caps_malloc(WMB_CAP, MALLOC_CAP_SPIRAM);
  if (mic.wmb) {
    memcpy(mic.wmb, "WMB1", 4);
    mic.bytes = 4;
  } else
    mic.full = true;
  if (xTaskCreate(audio_task, "mic", 6144, NULL, 5, &mic.worker) != pdPASS)
    return;
  for (int i = 1; i <= 4; i++)
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_iris_rpc_register(SERVICE, i, rpc, NULL));
}
