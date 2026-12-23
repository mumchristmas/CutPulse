#pragma once
#include "wm_nearby.h"
#include "wm_settings.h"

/* Single network task after startup. No shared Wi-Fi keys are accessed. */
enum wm_save wm_load_preferences(wm_settings_t *out, char sn[WM_SN_MAX + 1]);
enum wm_save wm_store_preferences(const wm_settings_t *desired, const char *sn);
