#pragma once
#include "esp_gsp.h"
#include "wm_metrics.h"
#include "wm_access.h"

typedef struct dashboard dashboard_t;
typedef struct {
  void (*sample)(wm_metrics_t *out);
  bool (*meter_test)(void);
  void (*preview)(bool enable);
  bool (*spectrum)(uint32_t session, uint32_t index, wm_spectrum_t *out);
  bool (*configure)(const wm_settings_t *settings);
  wm_access_t (*access)(enum wm_action action);
  bool (*discover)(void);
} dashboard_source_t;

/* The caller owns the returned controller and keeps the GSP UI alive. */
esp_gsp_err_t dashboard_create(esp_gsp_handle_t ui, dashboard_source_t source,
                               dashboard_t **out);
int dashboard_health(dashboard_t *d, unsigned *ticks);
/* Release only after the host has quiesced dispatch. */
void dashboard_destroy(dashboard_t *controller);
/* Route local pointer/v1 samples. A captured drag belongs to the plot until
 * release. All other samples retain normal GSP button routing. */
bool dashboard_pointer(dashboard_t *controller, int x, int y, bool pressed);
