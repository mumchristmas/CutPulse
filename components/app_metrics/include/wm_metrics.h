#pragma once
#include <stdbool.h>
#include <stdint.h>
#define WM_COLUMNS 60
/* S, X, Y, Z, A, C. The vendor API also has an unused B slot. */
#define WM_AXES 6
#define WM_C_CHANNEL (WM_AXES - 1)
/* WM-100 position vectors have a reserved slot between A and C. */
static inline bool wm_axes_changed(const int32_t *a, const int32_t *b) {
  return a[0] != b[0] || a[1] != b[1] || a[2] != b[2] || a[3] != b[3] ||
         a[5] != b[5];
}

#define WM_BLOCKS 80
#define WM_STEP_MS 500
#define WM_FEED_SLOTS 5
#define WM_BANDS 96
#define WM_RATE 16000
#define WM_HOP 1600
#include "wm_nearby.h"
#include "wm_settings.h"

enum wm_state {
  WM_FULL = -3,
  WM_WIFI_FAIL = -2,
  WM_NO_RAM = -1,
  WM_UNCONFIGURED = 0,
  WM_JOINING = 1,
  WM_WAITING = 2,
  WM_RX = 3,
  WM_REPLAY = 5
};
typedef struct {
  uint32_t slot; /* elapsed time / 500 ms + 1. Zero means no data */
  int16_t max10[WM_AXES];
  int32_t feed[WM_FEED_SLOTS];
  uint8_t available;
} wm_peak_t;
typedef struct {
  wm_peak_t history[WM_COLUMNS];
  uint32_t timestamp;
  int16_t now10[WM_AXES];
  int32_t rpm, feed, line, tool;
} wm_load_t;
typedef struct {
  uint32_t index, center_ms, cost_us;
  uint16_t hz;
  int16_t rms10;
  uint8_t bands[WM_BANDS];
} wm_spectrum_t;
typedef struct {
  uint32_t session, frames;
  bool preview, spectrum_full;
  int16_t level10[WM_BLOCKS], peak10;
  uint32_t blocks, clipped;
  bool ready, fault, testing, listening;
  uint32_t events, recorded_blocks;
} wm_audio_t;
typedef struct {
  wm_load_t load;
  wm_audio_t audio;
  wm_settings_t settings;
  wm_nearby_t near;
  unsigned searches;
  bool bound, finding;
  enum wm_save save;
  enum wm_state state;
  bool wifi, moving;
  uint32_t now_ms, samples, period_ms, usage;
} wm_metrics_t;

/* Called by the only producer. Empty half-seconds must stay empty. */
static inline void wm_accumulate(wm_load_t *m, uint32_t ms,
                                 const int16_t *load) {
  m->timestamp = ms;
  uint32_t slot = ms / WM_STEP_MS + 1;
  wm_peak_t *p = &m->history[slot % WM_COLUMNS];
  for (unsigned i = 0; i < WM_AXES; i++) {
    m->now10[i] = load[i];
    if (p->slot != slot || load[i] > p->max10[i])
      p->max10[i] = load[i];
  }
  if (p->slot != slot)
    p->available = 0;
  unsigned sub = (ms % WM_STEP_MS) / (WM_STEP_MS / WM_FEED_SLOTS);
  p->feed[sub] = m->feed;
  p->available |= 1u << sub;
  p->slot = slot;
}
