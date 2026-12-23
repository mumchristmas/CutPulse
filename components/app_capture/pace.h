#pragma once
#include <stdint.h>

typedef struct {
  int64_t next_us;
  unsigned hz;
} wm_pacer_t;

/* Relative tick sleeps truncate fractional ticks twice (conversion + wakeup).
 * Track an absolute deadline and round up. If a reply misses its deadline,
 * start over after a tick instead of queueing catch-up requests. */
static inline uint32_t wm_wait_ticks(wm_pacer_t *p, unsigned hz,
                                     int64_t start_us, int64_t end_us,
                                     unsigned tick_hz) {
  int64_t period = (1000000 + hz / 2) / hz;
  if (p->hz != hz || start_us - p->next_us >= period) {
    p->hz = hz;
    p->next_us = start_us;
  }
  p->next_us += period;
  int64_t left = p->next_us - end_us;
  if (left <= 0) {
    p->hz = 0;
    return 1;
  }
  return (uint32_t)((left * tick_hz + 999999) / 1000000);
}
