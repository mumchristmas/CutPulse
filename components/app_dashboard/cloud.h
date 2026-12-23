#pragma once
#include "esp_gsp.h"
#include "toolmap.h"

enum cloud_metric { SPINDLE, FEED, LEVEL, PEAK };
typedef struct cloud cloud_t;
typedef struct {
  char reading[40], low[12], high[12], coords[64];
  int tool;
  unsigned count, zoom10;
  bool example, previous, failed;
  enum cloud_metric metric;
} cloud_info_t;
cloud_t *cloud_create(void);
void cloud_destroy(cloud_t *c);
void cloud_enable(cloud_t *c, bool enable);
void cloud_touch(esp_gsp_handle_t ui, int32_t x, int32_t y, bool pressed,
                 void *ctx);
void cloud_draw(const esp_gsp_canvas_surface_t *s, void *ctx);
void cloud_reset(cloud_t *c);
void cloud_choose(cloud_t *c, enum cloud_metric metric);
bool cloud_update(cloud_t *c, uint32_t ms, bool offline, cloud_info_t *info);
bool cloud_pointer(cloud_t *c, int x, int y, bool pressed);
bool cloud_pinch(esp_gsp_handle_t ui, const esp_gsp_pinch_event_t *event,
                 void *ctx);
void cloud_history(cloud_t *c, unsigned id, unsigned n, unsigned tool,
                   bool machine);
