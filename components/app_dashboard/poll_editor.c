#include "poll_editor.h"
#include <stdio.h>
#include <stdlib.h>

void wm_editor_select(wm_editor_t *e, unsigned field) {
  e->field = field % WM_FIELDS;
  e->replace = true;
  e->error = WM_SAVE_IDLE;
}
void wm_editor_open(wm_editor_t *e, const wm_settings_t *s, unsigned field) {
  *e = (wm_editor_t){.active = true, .fixed = s->fixed};
  for (unsigned i = 0; i < WM_FIELDS; i++) {
    unsigned v = i < 4 ? s->ip[i] : i == WM_PORT_FIELD ? s->port : s->base;
    snprintf(e->digits[i], sizeof e->digits[i], "%u", v);
  }
  wm_editor_select(e, field);
}
void wm_editor_digit(wm_editor_t *e, unsigned digit) {
  if (digit > 9)
    return;
  char *s = e->digits[e->field];
  unsigned width = e->field < 4 ? 3 : e->field == WM_PORT_FIELD ? 5 : 2;
  unsigned n = e->replace || s[0] == '0' ? 0 : strlen(s);
  if (n == width)
    return;
  s[n] = (char)('0' + digit);
  s[n + 1] = 0;
  e->replace = false;
  e->error = WM_SAVE_IDLE;
}
void wm_editor_erase(wm_editor_t *e) {
  char *s = e->digits[e->field];
  if (*s)
    s[strlen(s) - 1] = 0;
  e->replace = false;
  e->error = WM_SAVE_IDLE;
}
bool wm_editor_parse(const wm_editor_t *e, wm_settings_t *value,
                     unsigned *bad_field) {
  wm_settings_t out = {.fixed = e->fixed};
  for (unsigned i = 0; i < WM_FIELDS; i++) {
    *bad_field = i;
    const char *s = e->digits[i];
    if (!*s)
      return false;
    char *end;
    unsigned long n = strtoul(s, &end, 10);
    if (*end || (i == 0 && (!n || n == 127 || n >= 224)))
      return false;
    if (i < 4) {
      if (n > 255)
        return false;
      out.ip[i] = n;
    } else if (i == WM_PORT_FIELD) {
      if (!n || n > UINT16_MAX)
        return false;
      out.port = n;
    } else {
      if (n < WM_MIN_HZ || n > WM_MAX_HZ)
        return false;
      out.base = n;
    }
  }
  if (!wm_valid_settings(&out))
    return false;
  *value = out;
  return true;
}
