#pragma once
#include "wm_metrics.h"
enum { FFT_N = 2048, FFT_HALF = FFT_N / 2 };
/* Owned by the one audio task. Precompute once, no allocations per frame. */
typedef struct {
  float window[FFT_N], real[FFT_N], imag[FFT_N];
  float cosine[FFT_HALF], sine[FFT_HALF], max_power[WM_BANDS];
  uint16_t reverse[FFT_N];
  uint8_t band[FFT_HALF + 1];
  int16_t previous[WM_HOP];
  float scale2;
  bool primed;
} wm_fft_t;
void wm_fft_init(wm_fft_t *s);
/* Read the first slot of one 100 ms stereo block. The first block primes the
 * window. */
bool wm_fft_push(wm_fft_t *s, const int16_t *stereo, wm_spectrum_t *out);

typedef struct {
  uint32_t second;
  int16_t max_rms10;
  uint16_t count;
  uint8_t peak[WM_BANDS];
} wm_second_t;
/* On a second boundary, publish the completed summary and start the next. */
bool wm_second_add(wm_second_t *cur, const wm_spectrum_t *f,
                   wm_second_t *completed);
