// SPDX-License-Identifier: Apache-2.0
#include "app_config.h"
#include "board_screen.h"
#include "capture.h"
#include "records.h"
#include "esp_iris.h"
#include "esp_log.h"
#include "iris_ota_support.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "wm100";

void app_main(void) {
  ESP_ERROR_CHECK_WITHOUT_ABORT(esp_iris_boot_probe());
  ESP_ERROR_CHECK(nvs_flash_init());
  /* Recovery must remain reachable even when the UI bundle cannot be loaded. */
  iris_ota_support_start();

  /* Provision shared credentials in Vibe Mode; consume them through app_config.
   */
  app_config_wifi_t wifi;
  const esp_err_t wifi_err = app_config_load_wifi(&wifi);
  if (wifi_err == ESP_OK) {
    ESP_LOGI(TAG, "Shared Wi-Fi configuration available");
  } else if (wifi_err == ESP_ERR_NVS_NOT_FOUND) {
    ESP_LOGI(TAG, "Wi-Fi unconfigured; set it up in Vibe Mode");
  } else {
    ESP_LOGW(
        TAG,
        "Shared Wi-Fi configuration unavailable (%s); check Vibe Mode settings",
        esp_err_to_name(wifi_err));
  }
  capture_start(wifi_err == ESP_OK ? &wifi : NULL);
  mbedtls_platform_zeroize(&wifi, sizeof(wifi));
  wm_records_init();
  ESP_ERROR_CHECK_WITHOUT_ABORT(board_screen_start());
}
