#include "dashboard.h"
#include "gsp_sim_bridge.h"
#include "history.h"
#include "spectrum.h"
#include "toolmap.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static dashboard_t *controller;
static wm_metrics_t v;
static wm_fft_t fft;
static wm_spectrum_t history[WM_BLOCKS];
static int16_t block[WM_HOP * 2];

static void reset(void) {
  fft.primed = false;
  v.audio = (wm_audio_t){.ready = true, .session = v.audio.session + 1};
}
static bool test(void) {
  reset();
  v.audio.testing = true;
  return true;
}
static void preview(bool enable) {
  if (enable) {
    reset();
    v.audio.preview = true;
  } else
    v.audio.preview = false;
}
static bool fetch(uint32_t session, uint32_t index, wm_spectrum_t *out) {
  if (!index || session != v.audio.session || index > v.audio.frames ||
      v.audio.frames - index >= WM_BLOCKS)
    return false;
  *out = history[(index - 1) % WM_BLOCKS];
  return true;
}
static wm_access_t mock_access(enum wm_action action) {
  static bool on;
  if (action != ACCESS_POLL)
    on = action == ACCESS_ENABLE;
  if (!on)
    return (wm_access_t){.state = WEB_OFF};
  if (getenv("WM_SIM_NO_WIFI"))
    return (wm_access_t){.state = WEB_NO_WIFI};
  return (wm_access_t){
      .state = WEB_ON, .code = 58217046, .url = "http://192.0.2.16"};
}
static bool find_peers(void) {
  if (!v.wifi || v.moving || wm_history_recording())
    return false;
  v.searches++;
  if (getenv("WM_SIM_FIND_MULTI")) {
    v.near = (wm_nearby_t){.count = 2,
                           .peers = {{{192, 0, 2, 17}, "TEST0917"},
                                     {{192, 0, 2, 38}, "TEST0938"}}};
  } else if (getenv("WM_SIM_FIND_ONE")) {
    v.near =
        (wm_nearby_t){.count = 1, .peers = {{{192, 0, 2, 17}, "TEST0917"}}};
    memcpy(v.settings.ip, v.near.peers[0].ip, 4);
    v.bound = true;
    v.state = WM_RX;
  } else
    v.near = (wm_nearby_t){0};
  return true;
}
static bool configure(const wm_settings_t *next) {
  if (!wm_valid_settings(next))
    v.save = WM_BAD_SETTINGS;
  else if (!wm_can_switch(&v.settings, next,
                          v.moving || wm_history_recording()))
    v.save = WM_BUSY;
  else if (getenv("WM_SIM_SAVE_FAIL"))
    v.save = WM_STORAGE_ERROR;
  else {
    v.settings = *next;
    v.save = WM_APPLIED;
  }
  return true;
}
static void sample(wm_metrics_t *out) {
  v.now_ms += 100;
  wm_history_pump(v.now_ms);
  wm_audio_t *a = &v.audio;
  a->listening = a->testing || a->preview || wm_history_recording();
  if (a->listening) {
    unsigned n = a->blocks++;
    int hz = n % 80 < 25 ? 1000 : n % 80 < 48 ? 3500 : 6000;
    for (int k = 0; k < WM_HOP; k++)
      block[k * 2] =
          3500 * sin(6.283185307 * hz * k / WM_RATE) + 43 * sin(k * k * .011);
    wm_spectrum_t *f = &history[a->frames % WM_BLOCKS];
    if (wm_fft_push(&fft, block, f)) {
      f->index = ++a->frames;
      f->center_ms = v.now_ms - 36;
      wm_history_audio(f);
      a->level10[n % WM_BLOCKS] = f->rms10;
      if (n == 1 || a->peak10 < f->rms10)
        a->peak10 = f->rms10;
    } else
      a->level10[0] = a->peak10 = -960;
    if (a->testing && a->blocks == WM_BLOCKS)
      a->testing = false;
  }
  if (getenv("WM_SIM_BATCH")) {
    /* Repeat one facing pass with a small idle gap. Only a gated recorder
     * may write to the explicit simulator fixture directory. */
    unsigned phase = (v.now_ms / 100) % 16;
    bool lost = getenv("WM_SIM_LOSS") && v.now_ms > 1900;
    v.state = lost ? WM_WAITING : WM_RX;
    v.moving = phase < 10 && !lost;
    if (!lost) {
      v.load.feed = v.moving ? 900 : 0;
      v.load.rpm = v.moving ? 12000 : 0;
      v.load.line = 11 + phase;
      v.load.tool = 1;
      int16_t loads[WM_AXES] = {v.moving ? 125 : 20, 5, 48, 34, 12, 6};
      wm_accumulate(&v.load, v.now_ms, loads);
      v.samples++;
      wm_observation_t obs = {.ms = v.now_ms,
                              .tool = 1,
                              .line = v.load.line,
                              .feed = v.load.feed,
                              .rpm = v.load.rpm,
                              .frame = 42,
                              .op_line = 10,
                              .state = v.moving,
                              .finished = phase >= 10,
                              .plot = v.moving,
                              .program = "FACE.nc",
                              .operation = "FACE"};
      memcpy(obs.load, loads, sizeof loads);
      obs.pos[6] = phase * 100;
      wm_history_enqueue(&obs);
    }
  } else if (getenv("WM_SIM_LIVE")) {
    v.state = v.now_ms < 11000 ? WM_RX : WM_WAITING;
    if (v.state == WM_RX) {
      int16_t loads[WM_AXES] = {124, 38, 186, 57, 22, 7};
      loads[2] = (v.samples % 9) * 46;
      v.load.feed = 600 + (v.samples % 12) * 75;
      v.load.rpm = 12000;
      v.load.tool = 3;
      v.load.line = 3721 + v.samples;
      wm_accumulate(&v.load, v.now_ms, loads);
      v.samples++;
      v.period_ms = wm_period_ms(wm_target_hz(&v.settings, true, true));
      v.moving = true;
    } else
      v.moving = false;
  }
  *out = v;
}
esp_gsp_err_t gsp_bridge_app_init(esp_gsp_handle_t ui) {
  wm_map_init();
  wm_history_start();
  wm_fft_init(&fft);
  v = (wm_metrics_t){.state = WM_WAITING, .wifi = true, .audio.ready = true};
  v.settings = wm_defaults();
  memcpy(v.settings.ip, (uint8_t[]){192, 168, 10, 198}, 4);
  if (getenv("WM_SIM_NEARBY")) {
    v.settings = wm_defaults();
    v.searches = 1;
    v.near = (wm_nearby_t){.count = 2,
                           .peers = {{{192, 0, 2, 17}, "TEST0917"},
                                     {{192, 0, 2, 38}, "TEST0938"}}};
  }
  if (getenv("WM_SIM_NO_WIFI")) {
    v.wifi = false;
    v.state = WM_UNCONFIGURED;
  }
  return dashboard_create(ui,
                          (dashboard_source_t){sample, test, preview, fetch,
                                               configure, mock_access,
                                               find_peers},
                          &controller);
}
void gsp_bridge_app_deinit(esp_gsp_handle_t ui) {
  dashboard_destroy(controller);
  wm_map_free();
  wm_history_stop();
  controller = NULL;
}
