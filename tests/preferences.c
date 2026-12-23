#include "preferences.h"
#include "nvs.h"
#include <assert.h>
#include <stdio.h>

static wm_settings_t legacy = {{192, 0, 2, 31}, 31111, 8, 1};
static unsigned char active[42], staged[42];
static int mode, writes;
esp_err_t nvs_open(const char *ns, int op, nvs_handle_t *h) {
  assert(!strcmp(ns, "wm100"));
  *h = op;
  return mode == 0 ? ESP_ERR_NVS_NOT_FOUND : ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char *name, void *value,
                       size_t *n) {
  assert(h == NVS_READONLY);
  if (!strcmp(name, "poll_v1")) {
    assert(*n == sizeof legacy);
    memcpy(value, &legacy, *n);
    return ESP_OK;
  }
  assert(!strcmp(name, "poll_v2") && *n == sizeof active);
  if (mode == 1)
    return ESP_ERR_NVS_NOT_FOUND;
  memcpy(value, active, *n);
  if (mode == 3)
    (*n)--;
  return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char *name, const void *p,
                       size_t n) {
  assert(h == NVS_READWRITE && !strcmp(name, "poll_v2") && n == sizeof staged);
  writes++;
  memcpy(staged, p, n);
  return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h) {
  assert(h == NVS_READWRITE);
  if (mode == 4)
    return E_FAIL;
  memcpy(active, staged, sizeof active);
  mode = 2;
  return ESP_OK;
}
void nvs_close(nvs_handle_t h) { (void)h; }
int main(void) {
  char sn[WM_SN_MAX + 1];
  wm_settings_t s;
  assert(wm_load_preferences(&s, sn) == WM_SAVE_IDLE && !s.ip[0] &&
         s.port == 30001 && s.base == 5 && !*sn && !writes);
  mode = 1;
  assert(wm_load_preferences(&s, sn) == WM_SAVE_IDLE &&
         !memcmp(&s, &legacy, sizeof s) && !*sn && !writes);
  assert(wm_store_preferences(&s, "SAMPLE_8907") == WM_APPLIED && writes == 1);
  assert(wm_load_preferences(&s, sn) == WM_SAVE_IDLE &&
         !strcmp(sn, "SAMPLE_8907"));
  s.ip[3] = 120;
  assert(wm_store_preferences(&s, sn) == WM_APPLIED);
  assert(wm_load_preferences(&s, sn) == WM_SAVE_IDLE && s.ip[3] == 120 &&
         s.port == 31111 && s.fixed && s.base == 8);
  mode = 4;
  s.ip[3] = 23;
  assert(wm_store_preferences(&s, "") == WM_STORAGE_ERROR);
  assert(wm_load_preferences(&s, sn) == WM_SAVE_IDLE && s.ip[3] == 120 && *sn);
  mode = 2;
  assert(wm_store_preferences(&s, "") == WM_APPLIED);
  assert(wm_load_preferences(&s, sn) == WM_SAVE_IDLE && !*sn);
  mode = 3;
  assert(wm_load_preferences(&s, sn) == WM_READ_ERROR && !*sn && !s.ip[0]);
  puts("PASS NVS first boot, v1 migration, v2 binding, address change, commit "
       "failure and truncated settings");
}
