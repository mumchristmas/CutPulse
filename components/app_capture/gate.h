#pragma once
#include <stdatomic.h>
#include <stdint.h>
#define PRE 20
#define POST 30
#define MAX_BLOCKS 600
typedef struct {
  int16_t ring[PRE][N], clip[MAX_BLOCKS][N];
  int64_t start_us;
  double baseline;
  int run, post, count;
  atomic_int saved, events;
} gate_t;
static void push_audio(gate_t *g, const int16_t *stereo, int64_t end) {
  int64_t energy = 0;
  for (int i = 0; i < N; i++) {
    int v = stereo[2 * i];
    energy += v * v;
  }
  double e = energy / (double)N;
  if (!g->count)
    g->baseline = e;
  g->run = (e > 1701766 && e > g->baseline * 6.31) ? g->run + 1 : 0;
  g->baseline += (e - g->baseline) / 40;
  int idx = g->count % PRE;
  if (g->run >= 2) {
    if (!g->post) {
      g->events++;
      g->saved = 0;
      int first = g->count > PRE ? g->count - PRE : 0;
      g->start_us = end - (g->count - first + 1) * 100000LL;
      for (int k = first; k < g->count; k++) {
        memcpy(g->clip[g->saved], g->ring[k % PRE], N * 2);
        g->saved++;
      }
    }
    g->post = POST + 1;
  }
  for (int i = 0; i < N; i++)
    g->ring[idx][i] = stereo[2 * i];
  if (g->post) {
    if (g->saved < MAX_BLOCKS) {
      memcpy(g->clip[g->saved], g->ring[idx], N * 2);
      g->saved++;
    }
    g->post--;
  }
  g->count++;
}
