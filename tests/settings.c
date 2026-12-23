#include "poll_editor.h"
#include "pace.h"
#include <assert.h>
#include <stdio.h>
static void type_number(wm_editor_t *e, unsigned field, unsigned n) {
  char text[12];
  snprintf(text, sizeof text, "%u", n);
  wm_editor_select(e, field);
  for (const char *p = text; *p; p++)
    wm_editor_digit(e, *p - '0');
}

static void cadence(void) {
  wm_pacer_t p = {0};
  int64_t start = 0;
  for (unsigned hz = 1; hz <= 20; hz++) {
    const int64_t epoch = start;
    for (unsigned i = 0; i < hz * 60; i++) {
      int64_t end = start + 1200 + (i * 731u) % 27000u;
      uint32_t ticks = wm_wait_ticks(&p, hz, start, end, 100);
      assert(ticks > 0);
      start = (end / 10000 + ticks) * 10000;
    }
    int64_t elapsed = start - epoch;
    assert(elapsed >= 59990000 && elapsed <= 60010000);
  }
  assert(wm_wait_ticks(&p, 8, start, start + 458000, 100) == 1);
  assert(!p.hz);
  start += 460000;
  assert(wm_wait_ticks(&p, 8, start, start + 4000, 100) == 13);
  puts("PASS: 1..20 Hz within one 10 ms tick over 60 s each, restart on overrun");
}
int main(void) {
  cadence();
  wm_settings_t initial = wm_defaults();
  assert(!initial.ip[0] && initial.port == 30001);
  memcpy(initial.ip, (uint8_t[]){192,168,10,198}, 4);
  wm_settings_t value = initial;
  unsigned bad;
  assert(wm_valid_settings(&initial));
  assert(wm_target_hz(&initial, false, false) == 2);
  assert(wm_target_hz(&initial, true, false) == 5);
  assert(wm_target_hz(&initial, true, true) == 10);
  wm_editor_t e;
  wm_editor_open(&e, &initial, 3);
  assert(wm_editor_parse(&e, &value, &bad) && !memcmp(&initial, &value, sizeof value));
  wm_editor_erase(&e);
  wm_editor_digit(&e, 4);
  assert(wm_editor_parse(&e, &value, &bad) && value.ip[3] == 194);
  assert(!wm_can_switch(&initial, &value, true));
  assert(wm_can_switch(&initial, &value, false));
  type_number(&e, 3, 198);
  for (unsigned field = 0; field < WM_FIELDS; field++) {
    wm_editor_open(&e, &initial, field);
    type_number(&e, field, field < 4 ? 256 : field == 4 ? 65536 : 21);
    wm_settings_t previous = value;
    assert(!wm_editor_parse(&e, &value, &bad) && bad == field);
    assert(!memcmp(&value, &previous, sizeof value));
    for (int i = 0; i < 5; i++)
      wm_editor_erase(&e);
    assert(!wm_editor_parse(&e, &value, &bad) && bad == field);
  }
  wm_editor_open(&e, &initial, 0);
  for (unsigned ip = 0; ip < 256; ip++) {
    type_number(&e, 0, ip);
    assert(wm_editor_parse(&e, &value, &bad) ==
           (ip > 0 && ip != 127 && ip < 224));
  }
  type_number(&e, 0, 10);
  type_number(&e, 1, 0);
  type_number(&e, 2, 0);
  type_number(&e, 3, 1);
  type_number(&e, 4, 0);
  assert(!wm_editor_parse(&e, &value, &bad) && bad == 4);
  type_number(&e, 4, 65535);
  assert(wm_editor_parse(&e, &value, &bad) && value.port == 65535);
  wm_editor_open(&e, &initial, 5);
  type_number(&e, 5, 0);
  assert(!wm_editor_parse(&e, &value, &bad) && bad == 5);
  for (unsigned n = 1; n <= WM_MAX_HZ; n++) {
    type_number(&e, 5, n);
    for (int fixed = 0; fixed <= 1; fixed++) {
      e.fixed = fixed;
      assert(wm_editor_parse(&e, &value, &bad));
      assert(wm_can_switch(&initial, &value, true));
      assert(wm_target_hz(&value, true, false) == n);
      assert(wm_target_hz(&value, false, false) == (fixed || n < 2 ? n : 2));
      assert(wm_target_hz(&value, false, true) == (fixed ? n : n > 10 ? 20 : 2 * n));
      unsigned ms = wm_period_ms(n);
      assert((1000 + ms / 2) / ms == n);
    }
  }
  puts("PASS: address validation, replacement, port limits, live switch guard, 1..20 Hz adaptive and fixed");
}
