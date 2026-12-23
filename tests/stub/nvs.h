#pragma once
#include <stddef.h>
typedef int nvs_handle_t;
typedef int esp_err_t;
enum { ESP_OK, ESP_ERR_NVS_NOT_FOUND, NVS_READONLY, NVS_READWRITE, E_FAIL };
esp_err_t nvs_open(const char *ns, int op, nvs_handle_t *h);
esp_err_t nvs_get_blob(nvs_handle_t h, const char *name, void *data,
                       size_t *size);
esp_err_t nvs_set_blob(nvs_handle_t h, const char *name, const void *data,
                       size_t size);
esp_err_t nvs_commit(nvs_handle_t h);
void nvs_close(nvs_handle_t h);
