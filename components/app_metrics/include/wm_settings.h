#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum { WM_MIN_HZ = 1, WM_MAX_HZ = 20 };
/* Stored as poll_v1 in the application's NVS namespace. Port is host order. */
typedef struct {
  uint8_t ip[4];
  uint16_t port;
  uint8_t base, fixed;
} wm_settings_t;
_Static_assert(sizeof(wm_settings_t) == 8, "poll_v1 layout");

enum wm_save {
  WM_SAVE_IDLE,
  WM_SAVING,
  WM_APPLIED,
  WM_BUSY,
  WM_BAD_SETTINGS,
  WM_STORAGE_ERROR,
  WM_READ_ERROR
};

static inline wm_settings_t wm_defaults(void) {
  return (wm_settings_t){{0, 0, 0, 0}, 30001, 5, 0};
}
static inline bool wm_same_address(const wm_settings_t *a,
                                   const wm_settings_t *b) {
  return a->port == b->port && !memcmp(a->ip, b->ip, sizeof(a->ip));
}
static inline bool wm_valid_settings(const wm_settings_t *s) {
  return s && s->ip[0] && s->ip[0] != 127 && s->ip[0] < 224 && s->port &&
         s->fixed <= 1 && s->base >= WM_MIN_HZ && s->base <= WM_MAX_HZ;
}
static inline unsigned wm_target_hz(const wm_settings_t *s, bool moving,
                                    bool boost) {
  if (s->fixed)
    return s->base;
  if (boost)
    return 2 * s->base > WM_MAX_HZ ? WM_MAX_HZ : 2 * s->base;
  return moving || s->base < 2 ? s->base : 2;
}
static inline bool wm_can_switch(const wm_settings_t *old,
                                 const wm_settings_t *next,
                                 bool in_progress) {
  return !in_progress || wm_same_address(old, next);
}
static inline unsigned wm_period_ms(unsigned hz) {
  return (1000u + hz / 2u) / hz;
}
