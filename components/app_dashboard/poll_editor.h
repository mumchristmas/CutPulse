#pragma once
#include "wm_settings.h"

enum { WM_PORT_FIELD = 4, WM_RATE_FIELD = 5, WM_FIELDS = 6 };
typedef struct {
  char digits[WM_FIELDS][6];
  unsigned field;
  bool active, replace, fixed, saving;
  enum wm_save error;
} wm_editor_t;

void wm_editor_open(wm_editor_t *e, const wm_settings_t *s, unsigned field);
void wm_editor_select(wm_editor_t *e, unsigned field);
void wm_editor_digit(wm_editor_t *e, unsigned digit);
void wm_editor_erase(wm_editor_t *e);
/* Leave the original profile untouched if a field is incomplete or invalid. */
bool wm_editor_parse(const wm_editor_t *e, wm_settings_t *value,
                     unsigned *bad_field);
