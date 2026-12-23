#pragma once
#include "wm_metrics.h"
#include <stddef.h>

/* The first sequence is 1. Keep high-rate audio in a parallel ring so a
 * rotation never needs to fetch 96 bins per vertex. All coordinates in um. */
#define WM_MAP_CAP 16384u
#define WM_MAP_SKEW 75
#define WM_MAP_MUTE INT16_MIN
typedef struct {
  int32_t xyz[3];
  uint16_t feed;
  int16_t s10, rms10;
  uint16_t hz;
} wm_dot_t;

typedef struct {
  uint32_t first, end, serial, generation;
  int tool;
  unsigned segments;
  bool machine;
} wm_span_t;

bool wm_map_init(void);
void wm_map_free(void);
/* End the live view when changing to a different machine. */
void wm_map_detach(void);
void wm_map_add(uint32_t ms, uint32_t frame_id, int tool, const int32_t *xyz,
                int feed, int16_t s10, bool timed);
/* Isolated machine-coordinate spans allow T0 and F0 during manual moves. */
void wm_map_machine(uint32_t ms, uint32_t frame_id, int tool, const int32_t *xyz,
                    int feed, int16_t s10, bool timed);
void wm_map_fft(const wm_spectrum_t *frame);
/* serial=0 follows the currently recording tool/frame. */
wm_span_t wm_map_span(uint32_t serial);
bool wm_map_copy(uint32_t first, size_t n, wm_dot_t *dst);
bool wm_map_bands(uint32_t id, uint8_t out[WM_BANDS]);
