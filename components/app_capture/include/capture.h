#pragma once
#include "app_config.h"
/* Call once after Iris startup. */
void capture_start(const app_config_wifi_t *wifi);
#include "wm_metrics.h"
/* Read a value copy from the UI task. No access to PCM or networking. */
void capture_snapshot(wm_metrics_t *out);
/* Queue one local edit. Completion is published through the UI snapshot. */
bool capture_discover(void);
bool capture_configure(const wm_settings_t *value);
/* Offline only. Does not write the event clip. */
bool capture_meter_test(void);
/* Preview never feeds the event gate. A running machine always has priority. */
void capture_preview(bool enable);
bool capture_spectrum(uint32_t session, uint32_t index, wm_spectrum_t *frame);
