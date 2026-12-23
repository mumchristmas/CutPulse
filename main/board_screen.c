#include "board_screen.h"
#include "app_display.h"
#include "capture.h"
#include "dashboard.h"
#include "esp_gsp_debug.h"
#include "esp_iris.h"
#include "esp_iris_service_profiles.h"
#include "esp_log.h"
#include "iris_screen_mirror.h"
#include "records.h"
#include "ui_bundle.h"
#include <stdio.h>
#include <string.h>

/* Only local Iris can provide pointer samples. No CNC commands exist on this
 * UI. */
static struct {
  esp_gsp_handle_t ui;
  dashboard_t *dashboard;
  esp_gsp_err_t init;
} screen;

static esp_err_t pointer(const esp_iris_rpc_request_t *req, uint8_t *response,
                         size_t cap, size_t *size, void *ctx) {
  const uint8_t *p = req->payload;
  if (req->payload_size != ESP_IRIS_POINTER_MESSAGE_SIZE ||
      cap < req->payload_size || p[0] > 2 || p[1] || p[6] || p[7])
    return ESP_ERR_INVALID_ARG;
  uint16_t x = p[2] | (p[3] << 8), y = p[4] | (p[5] << 8);
  if (x >= 480 || y >= 480)
    return ESP_ERR_INVALID_ARG;
  if (!dashboard_pointer(screen.dashboard, x, y, p[0] != 2) &&
      esp_gsp_inject_touch(screen.ui, x, y, p[0] != 2) != ESP_GSP_OK)
    return ESP_FAIL;
  memcpy(response, p, req->payload_size);
  *size = req->payload_size;
  return ESP_OK;
}
/* Diagnostic only. No access code or token is available over this RPC. */
static esp_err_t diagnostics(const esp_iris_rpc_request_t *req, uint8_t *out,
                             size_t cap, size_t *size, void *ctx) {
  unsigned ticks;
  int err = dashboard_health(screen.dashboard, &ticks);
  wm_access_t web = wm_access(ACCESS_POLL);
  int n =
      snprintf((char *)out, cap, "ui=%d last_error=%d ticks=%u web=%d url=%s",
               (int)screen.init, err, ticks, (int)web.state, web.url);
  if (n < 0 || n >= (int)cap)
    return ESP_ERR_INVALID_SIZE;
  *size = n;
  return ESP_OK;
}
esp_err_t board_screen_start(void) {
  esp_gsp_config_t config;
  esp_gsp_esp_lcd_config_t display;
  esp_err_t result = ui_bundle_open(&config);
  if (result != ESP_OK)
    return result;
  result = app_display_init(&display);
  if (result != ESP_OK)
    return result;
  result = iris_screen_mirror_init();
  if (result != ESP_OK)
    return result;
  if (esp_gsp_esp_lcd_start(&config, &display, &screen.ui) != ESP_GSP_OK)
    return ESP_FAIL;
  ESP_ERROR_CHECK_WITHOUT_ABORT(iris_screen_mirror_attach(screen.ui));
  dashboard_source_t source = {.sample = capture_snapshot,
                               .preview = capture_preview,
                               .spectrum = capture_spectrum,
                               .configure = capture_configure,
                               .access = wm_access,
                               .discover = capture_discover};
  screen.init = dashboard_create(screen.ui, source, &screen.dashboard);
  ESP_ERROR_CHECK_WITHOUT_ABORT(
      esp_iris_rpc_register(100, 5, diagnostics, NULL));
  if (screen.init != ESP_GSP_OK)
    return ESP_FAIL;
  ESP_ERROR_CHECK_WITHOUT_ABORT(esp_iris_rpc_register(
      ESP_IRIS_POINTER_SERVICE_ID, ESP_IRIS_POINTER_METHOD_ID, pointer, NULL));
  ESP_LOGI("dashboard", "screen ready, touch=%d", display.touch != NULL);
  return ESP_OK;
}
