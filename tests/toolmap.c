/* Host-only regression tests. cc -Icomponents/app_metrics/include
 * tests/toolmap.c components/app_metrics/toolmap.c -o /tmp/test-map */
#include "toolmap.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static wm_spectrum_t frame;
static void sound(unsigned t, unsigned hz, int rms, unsigned level) {
  frame.center_ms = t;
  frame.hz = hz;
  frame.rms10 = rms;
  memset(frame.bands, level, sizeof frame.bands);
  wm_map_fft(&frame);
}
static void point(unsigned t, int plane, int tool, bool timed) {
  int32_t pos[3] = {-13542, 4700, 1200};
  wm_map_add(t, plane, tool, pos, 1749, 596, timed);
}
int main(void) {
  assert(wm_map_init());
  assert(!wm_map_span(0).serial);
  wm_dot_t p[10];
  uint8_t bins[WM_BANDS];
  point(1000, 1, 1, true);
  assert(wm_map_copy(1, 1, p) && p->rms10 == WM_MAP_MUTE);
  assert(!wm_map_bands(1, bins));
  sound(924, 3500, -330, 11);
  assert(!wm_map_bands(1, bins));
  sound(925, 2000, -300, 15);
  assert(wm_map_bands(1, bins) && bins[95] == 15);
  sound(1025, 1016, -260, 61);
  assert(wm_map_bands(1, bins) && bins[0] == 61);
  point(1100, 1, 1, false);
  sound(1100, 1500, -330, 80);
  assert(!wm_map_bands(2, bins));
  point(1130, 1, 1, true);
  assert(wm_map_bands(3, bins) && bins[60] == 80);
  assert(wm_map_copy(1, 3, p));
  assert(p[0].xyz[0] == -13542 && p[0].s10 == 596 && p[0].hz == 1016 &&
         p[0].rms10 == -260);
  assert(p[1].rms10 == WM_MAP_MUTE && p[2].hz == 1500);
  point(1500, 2, 1, true);
  point(1700, 2, 5, true);
  wm_span_t s = wm_map_span(0);
  assert(s.tool == 5 && s.serial == 3 && s.segments == 3 && s.first == 5 &&
         s.end == 6);
  assert(wm_map_span(1).end == 4 && wm_map_span(2).end == 5);
  for (unsigned i = 0; i < WM_MAP_CAP + 20; i++)
    point(2000 + 100 * i, 2, 5, true);
  s = wm_map_span(0);
  assert(s.segments == 1 && s.end - s.first == WM_MAP_CAP);
  assert(!wm_map_copy(1, 1, p) && !wm_map_bands(3, bins));
  assert(wm_map_copy(WM_MAP_CAP - 5, 10, p));
  assert(!wm_map_copy(s.end - 5, 10, p));
  for (unsigned i = 0; i < 48; i++)
    point(2000000 + i * 200, 100 + i, 5, true);
  assert(wm_map_span(0).segments == 32);
  assert(wm_map_span(1).serial == wm_map_span(0).serial);
  s = wm_map_span(0);
  wm_map_detach();
  assert(!wm_map_span(0).segments && !wm_map_copy(s.end - 1, 1, p));
  point(2020000, 147, 5, true);
  wm_span_t after = wm_map_span(0);
  assert(after.segments == 1 && after.serial != s.serial && after.first == s.end);
  wm_map_free();
  printf("PASS: %u-point ring, skew gating, nearest FFT, 96 bands, tool and "
         "frame isolation, wrap\n",
         WM_MAP_CAP);
}
