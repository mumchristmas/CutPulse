#include "preferences.h"
#include "nvs.h"

static const char ns[] = "wm100";
static const char key[] = "poll_v2";
typedef struct {
  wm_settings_t settings;
  char sn[WM_SN_MAX + 1];
  uint8_t reserved;
} binding_t;
_Static_assert(sizeof(binding_t) == 42, "poll_v2");

/* Read legacy settings in place. Do not persist an unverified serial number. */
enum wm_save wm_load_preferences(wm_settings_t *out, char sn[WM_SN_MAX + 1]) {
  *out = wm_defaults();
  sn[0] = 0;
  nvs_handle_t h;
  esp_err_t err = nvs_open(ns, NVS_READONLY, &h);
  binding_t saved = {0};
  size_t length = sizeof saved, expected = length;
  if (err == ESP_OK) {
    err = nvs_get_blob(h, key, &saved, &length);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
      length = expected = sizeof saved.settings;
      err = nvs_get_blob(h, "poll_v1", &saved.settings, &length);
    }
    nvs_close(h);
  }
  if (err == ESP_ERR_NVS_NOT_FOUND)
    return WM_SAVE_IDLE;
  if (err != ESP_OK || length != expected ||
      !wm_valid_settings(&saved.settings) || saved.sn[WM_SN_MAX] ||
      saved.reserved)
    return WM_READ_ERROR;
  *out = saved.settings;
  memcpy(sn, saved.sn, sizeof saved.sn);
  return WM_SAVE_IDLE;
}

enum wm_save wm_store_preferences(const wm_settings_t *desired,
                                  const char *sn) {
  if (!wm_valid_settings(desired) || strlen(sn) > WM_SN_MAX)
    return WM_BAD_SETTINGS;
  binding_t value = {.settings = *desired};
  memcpy(value.sn, sn, strlen(sn) + 1);
  nvs_handle_t h;
  if (nvs_open(ns, NVS_READWRITE, &h) != ESP_OK)
    return WM_STORAGE_ERROR;
  esp_err_t err = nvs_set_blob(h, key, &value, sizeof value);
  if (err == ESP_OK)
    err = nvs_commit(h);
  nvs_close(h);
  if (err != ESP_OK)
    return WM_STORAGE_ERROR;
  wm_settings_t check;
  char actual[WM_SN_MAX + 1];
  return wm_load_preferences(&check, actual) == WM_SAVE_IDLE &&
                 !memcmp(&check, desired, sizeof check) && !strcmp(actual, sn)
             ? WM_APPLIED
             : WM_STORAGE_ERROR;
}
