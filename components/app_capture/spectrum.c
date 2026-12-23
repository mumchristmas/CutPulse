#include "spectrum.h"
#include <math.h>
#include <string.h>
_Static_assert(sizeof(wm_second_t) == 104, "WMB1 size");
_Static_assert(sizeof(wm_spectrum_t) == 112, "Iris FFT record size");
_Static_assert(FFT_N > WM_HOP && FFT_N <= 2 * WM_HOP, "overlap");
void wm_fft_init(wm_fft_t *s) {
  const double tau = 6.2831853071795864769;
  double sum = 0;
  for (unsigned i = 0; i < FFT_N; i++) {
    double w = 0.5 - 0.5 * cos(tau * i / (FFT_N - 1));
    sum += w;
    s->window[i] = (float)w;
    unsigned j = 0;
    for (unsigned bit = 1; bit < FFT_N; bit <<= 1)
      j = j * 2 + !!(i & bit);
    s->reverse[i] = j;
  }
  for (unsigned i = 0; i < FFT_HALF; i++) {
    s->cosine[i] = (float)cos(tau * i / FFT_N);
    s->sine[i] = (float)-sin(tau * i / FFT_N);
    s->band[i] = i * WM_BANDS / FFT_HALF;
  }
  s->band[FFT_HALF] = WM_BANDS - 1;
  double scale = 2.0 / (sum * 32768.);
  s->scale2 = (float)(scale * scale);
  s->primed = false;
}
bool wm_fft_push(wm_fft_t *s, const int16_t *stereo, wm_spectrum_t *out) {
  if (!s->primed) {
    for (unsigned i = 0; i < WM_HOP; i++)
      s->previous[i] = stereo[2 * i];
    s->primed = true;
    return false;
  }
  /* Frame n starts at n * 1600, exactly as Spectrum.block() on desktop. */
  int64_t energy = 0;
  for (unsigned i = 0; i < FFT_N; i++) {
    int x = i < WM_HOP ? s->previous[i] : stereo[(i - WM_HOP) * 2];
    energy += x * x;
    s->real[s->reverse[i]] = s->window[i] * x;
  }
  for (unsigned i = 0; i < WM_HOP; i++)
    s->previous[i] = stereo[2 * i];
  memset(s->imag, 0, sizeof s->imag);
  for (unsigned half = 1; half < FFT_N; half <<= 1) {
    unsigned step = FFT_HALF / half;
    for (unsigned start = 0; start < FFT_N; start += half * 2) {
      for (unsigned k = 0, t = 0; k < half; k++, t += step) {
        unsigned a = start + k, b = a + half;
        float c = s->cosine[t], sn = s->sine[t];
        float re = c * s->real[b] - sn * s->imag[b];
        float im = c * s->imag[b] + sn * s->real[b];
        s->real[b] = s->real[a] - re;
        s->imag[b] = s->imag[a] - im;
        s->real[a] += re;
        s->imag[a] += im;
      }
    }
  }
  memset(s->max_power, 0, sizeof s->max_power);
  float maxp = 0;
  unsigned dominant = 0;
  for (unsigned i = 1; i <= FFT_HALF; i++) {
    float p = s->real[i] * s->real[i] + s->imag[i] * s->imag[i];
    unsigned b = s->band[i];
    if (p > s->max_power[b])
      s->max_power[b] = p;
    if (p > maxp) {
      maxp = p;
      dominant = i;
    }
  }
  for (unsigned b = 0; b < WM_BANDS; b++) {
    float power = s->max_power[b] * s->scale2;
    int v =
        power > 2.51188643e-10f ? (int)lrintf(96.f + 10.f * log10f(power)) : 0;
    out->bands[b] = v > 96 ? 96 : v;
  }
  out->hz = maxp * s->scale2 > 2.51188643e-10f
                ? (dominant * WM_RATE + FFT_HALF) / FFT_N
                : 0;
  out->rms10 = (int16_t)lrintf(
      100.f *
      log10f(fmaxf(2.51188643e-10f, (float)energy / (FFT_N * 1073741824.f))));
  return true;
}
bool wm_second_add(wm_second_t *cur, const wm_spectrum_t *f,
                   wm_second_t *completed) {
  uint32_t sec = f->center_ms / 1000;
  bool flush = cur->count && cur->second != sec;
  if (flush)
    *completed = *cur;
  if (flush || !cur->count) {
    memset(cur, 0, sizeof *cur);
    cur->second = sec;
    cur->max_rms10 = -960;
  }
  cur->count++;
  if (cur->max_rms10 < f->rms10)
    cur->max_rms10 = f->rms10;
  for (unsigned i = 0; i < WM_BANDS; i++)
    if (cur->peak[i] < f->bands[i])
      cur->peak[i] = f->bands[i];
  return flush;
}
