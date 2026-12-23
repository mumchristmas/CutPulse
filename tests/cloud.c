/* White-box checks for pinch events missing from the single-pointer bridge. */
#include "../components/app_dashboard/cloud.c"
#include <assert.h>
static bool pinch(cloud_t *c, esp_gsp_pinch_phase_t phase, int x, int y,
                  int percent) {
  esp_gsp_pinch_event_t e = {.phase = phase,
                             .center_x = x,
                             .center_y = y,
                             .relative_scale_q16 =
                                 esp_gsp_scale_q16_from_percent(percent)};
  return cloud_pinch(NULL, &e, c);
}
int main(void) {
  assert(wm_map_init());
  cloud_info_t v;
  cloud_t *c = cloud_create();
  assert(c && !pinch(c, ESP_GSP_PINCH_BEGIN, 200, 200, 100));
  cloud_enable(c, true);
  assert(cloud_update(c, 100, true, &v) && v.example && v.count == 13954);
  int peak = 0;
  for (unsigned i = 0; i < v.count; i++)
    if (c->dots[i].s10 > peak)
      peak = c->dots[i].s10;
  char peak_text[24];
  snprintf(peak_text, sizeof peak_text, "%d.%d%%", peak / 10, peak % 10);
  assert(peak > 300 && strstr(v.reading, peak_text));
  unsigned chosen = c->picked;
  assert(!pinch(c, ESP_GSP_PINCH_BEGIN, 240, 361, 100));
  assert(pinch(c, ESP_GSP_PINCH_BEGIN, 291, 180, 100));
  assert(pinch(c, ESP_GSP_PINCH_UPDATE, 300, 195, 140));
  assert(pinch(c, ESP_GSP_PINCH_UPDATE, 304, 197, 200));
  assert(cloud_update(c, 200, true, &v) && v.zoom10 == 20 &&
         c->picked == chosen);
  /* (291,180) was (51,-23) from center. At 2x it must move to (304,197). */
  assert(fabsf(c->pan_x + 38) < .01f && fabsf(c->pan_y - 40) < .01f);
  assert(pinch(c, ESP_GSP_PINCH_UPDATE, 308, 213, 200));
  assert(cloud_update(c, 300, true, &v) && v.zoom10 == 20 &&
         c->picked == chosen);
  assert(fabsf(c->pan_x + 34) < .01f && fabsf(c->pan_y - 56) < .01f);
  assert(pinch(c, ESP_GSP_PINCH_UPDATE, 252, 140, 1500));
  assert(cloud_update(c, 400, true, &v) && v.zoom10 == 80);
  assert(pinch(c, ESP_GSP_PINCH_UPDATE, 240, 128, 10));
  assert(cloud_update(c, 500, true, &v) && v.zoom10 == 5);
  assert(pinch(c, ESP_GSP_PINCH_END, 0, 0, 0));
  cloud_reset(c);
  assert(cloud_update(c, 600, true, &v) && v.zoom10 == 10 && c->pan_x == 0 &&
         c->pan_y == 0);
  assert(!cloud_pointer(c, 405, 370, true) &&
         !cloud_pointer(c, 405, 370, false));
  assert(cloud_pointer(c, 449, 226, true) && cloud_pointer(c, 449, 154, true) &&
         cloud_pointer(c, 449, 154, false));
  assert(cloud_update(c, 700, true, &v) && v.zoom10 == 20);
  /* Check tap picking in zoomed coordinates against a known visible point. */
  wm_dot_t *p = NULL;
  for (unsigned i = 0; i < v.count; i++) {
    wm_dot_t *dot = &c->dots[i];
    /* Upper edge of the 28 mm bore, well inside the 2x viewport. */
    if (dot->xyz[0] == 14000 && !dot->xyz[1] && dot->xyz[2] == -2000) {
      p = dot;
      break;
    }
  }
  assert(p);
  camera_t cam = camera(c, v.count);
  vec_t q = project(&cam, p->xyz[0] - cam.origin.x, p->xyz[1] - cam.origin.y,
                    p->xyz[2] - cam.origin.z);
  int x = (int)(q.x + .5f), y = (int)(q.y + .5f);
  assert(x >= 0 && x < W && y >= Y0 && y < BOTTOM);
  cloud_touch(NULL, 16 + x, 64 + y, true, c);
  cloud_touch(NULL, 16 + x, 64 + y, false, c);
  assert(cloud_update(c, 800, true, &v) && c->picked != chosen);
  p = &c->dots[c->picked - c->span.first];
  q = project(&cam, p->xyz[0] - cam.origin.x, p->xyz[1] - cam.origin.y,
              p->xyz[2] - cam.origin.z);
  assert((int)(q.x + .5f) == x && (int)(q.y + .5f) == y);
  int32_t xyz[3] = {5000, 7800, -1234};
  wm_map_add(1000, 44, 5, xyz, 618, 59, true);
  cloud_choose(c, LEVEL);
  assert(cloud_update(c, 1000, false, &v) && v.count == 1 && v.tool == 5 &&
         !v.example);
  assert(strstr(v.reading, "无数据") && strstr(v.coords, "-1.23"));
  wm_spectrum_t f = {.center_ms = 1040, .hz = 3500, .rms10 = -273};
  wm_map_fft(&f);
  assert(cloud_update(c, 1500, false, &v) && strstr(v.reading, "-27.3"));
  cloud_choose(c, PEAK);
  assert(cloud_update(c, 1600, false, &v) && strstr(v.reading, "3500"));
  wm_map_add(1690, 45, 1, xyz, 810, 160, true);
  assert(cloud_update(c, 1700, false, &v) && v.tool == 1);
  cloud_touch(NULL, 220, 35, true, c);
  cloud_touch(NULL, 220, 35, false, c);
  assert(cloud_update(c, 1800, false, &v) && v.previous && v.tool == 5);
  cloud_reset(c);
  assert(cloud_update(c, 1900, false, &v) && !v.previous && v.tool == 1);
  cloud_destroy(c);
  wm_map_free();
  puts("PASS: pinch anchor and pan, bounds, reset, rail, pick at 2x, demo "
       "isolation, delayed sound, tool history");
}
