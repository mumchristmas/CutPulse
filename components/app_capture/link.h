#pragma once
#include "app_config.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
void link_start(const app_config_wifi_t *wifi);
bool link_active(void);
int link_status(char *out, size_t cap);
int link_read(unsigned index, unsigned offset, void *out, size_t cap);
int link_replay(const uint8_t *buf, size_t n);
#include "wm_metrics.h"
bool link_discover(void);
bool link_configure(const wm_settings_t *value);
int link_preferences(char *out, size_t cap);
void link_snapshot(wm_metrics_t *out);
uint32_t link_elapsed_ms(void);
