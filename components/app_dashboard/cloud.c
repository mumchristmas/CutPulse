#include "cloud.h"
#include "history.h"
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
  W = 448,
  H = 244,
  Y0 = 40,
  BOTTOM = 238,
  FFT_TOP = 181,
  SCALE_X = 185,
  SCALE_W = 108
};
typedef struct {
  uint16_t color;
  int16_t depth;
} pixel_t;
typedef struct {
  float x, y, z;
} vec_t;
typedef struct {
  float ca, sa, ce, se, scale, cx, cy, depth;
  vec_t origin, radius;
} camera_t;

typedef struct {
  bool down, captured, drag;
  int start_x, start_y, last_x, last_y;
} gesture_t;
struct cloud {
  /* The panel and the USB pointer have separate lifetimes. Both send the
   * same gestures to the UI timer without touching the renderer or the map. */
  atomic_bool enabled;
  atomic_int dx, dy, tap, zoom_dy;
  gesture_t panel, usb;
  /* Publish pairs of pixels without blocking the GSP canvas reader. */
  atomic_uint front[W * H / 2];
  pixel_t back[W * H];
  wm_dot_t dots[WM_MAP_CAP];
  const uint8_t *asset;
  unsigned demo_count;
  unsigned saved, loaded, saved_n, saved_tool;
  bool saved_machine;
  wm_span_t span;
  uint32_t browse, picked, last_refresh;
  bool dirty, example, hot;
  enum cloud_metric metric;
  float yaw, elevation, zoom, pan_x, pan_y;
  struct {
    bool active;
    float x, y, zoom, pan_x, pan_y;
  } pinch;
  int clip_bottom;
  int low, high;
  uint16_t colors[256];
};

#define RGB(x)                                                                 \
  ((((uint32_t)(x) >> 8) & 0xf800u) | (((uint32_t)(x) >> 5) & 0x7e0u) |        \
   (((uint32_t)(x) >> 3) & 31u))
#define BG RGB(0x0a1018)
#define GRAY RGB(0x526075)
static void demo_open(cloud_t *c) {
#ifdef ESP_PLATFORM
  extern const uint8_t start[] asm("_binary_demo_bin_start");
  extern const uint8_t end[] asm("_binary_demo_bin_end");
  const uint8_t *asset = start;
  size_t bytes = (size_t)(end - start);
#else
  FILE *f = fopen(WM_DEMO_FILE, "rb");
  if (!f)
    return;
  fseek(f, 0, SEEK_END);
  size_t bytes = ftell(f);
  rewind(f);
  uint8_t *asset = malloc(bytes);
  bool ok = asset && fread(asset, 1, bytes, f) == bytes;
  fclose(f);
  if (!ok) {
    free(asset);
    return;
  }
#endif
  _Static_assert(sizeof(wm_dot_t) == 20, "demo.bin layout");
  c->asset = asset;
  uint32_t n = 0;
  if (bytes >= 4)
    memcpy(&n, asset, 4);
  if (n <= WM_MAP_CAP && bytes == 4 + n * (sizeof(wm_dot_t) + WM_BANDS))
    c->demo_count = n;
}
static int bound(int x, int lo, int hi) {
  return x < lo ? lo : x > hi ? hi : x;
}
void cloud_reset(cloud_t *c) {
  if (!c)
    return;
  c->zoom = 1;
  c->pan_x = c->pan_y = 0;
  c->pinch.active = false;
  c->yaw = -.32f;
  c->elevation = .75f;
  c->browse = 0;
  c->dirty = true;
}
cloud_t *cloud_create(void) {
  cloud_t *c = calloc(1, sizeof(*c));
  if (!c)
    return NULL;
  demo_open(c);
  cloud_reset(c);
  static const uint8_t ramp[][3] = {{56, 96, 188},  {31, 175, 230},
                                    {50, 228, 185}, {247, 213, 94},
                                    {255, 103, 65}, {255, 67, 88}};
  for (int i = 0; i < 256; i++) {
    int j = i < 255 ? i / 51 : 4, t = i - j * 51;
    unsigned color = 0;
    for (int k = 0; k < 3; k++)
      color = color * 256 + (ramp[j][k] * (51 - t) + ramp[j + 1][k] * t) / 51;
    c->colors[i] = RGB(color);
  }
  return c;
}
void cloud_destroy(cloud_t *c) {
#ifndef ESP_PLATFORM
  if (c)
    free((void *)c->asset);
#endif
  free(c);
}
void cloud_enable(cloud_t *c, bool enable) {
  if (!c)
    return;
  c->enabled = enable;
  if (enable)
    c->dirty = true;
}
void cloud_choose(cloud_t *c, enum cloud_metric m) {
  if (!c)
    return;
  c->hot = c->metric == m;
  c->metric = m;
  c->dirty = true;
}
static bool gesture(cloud_t *c, gesture_t *g, int x, int y, bool pressed) {
  if (!pressed) {
    bool used = g->captured;
    if (used && !g->drag && c->enabled)
      c->tap = (g->start_y << 10) + g->start_x;
    g->down = false;
    g->captured = false;
    return used;
  }
  if (!g->down) {
    g->down = true;
    g->captured = c->enabled && ((y >= 104 && y < 308 && x >= 16 && x < 464) ||
                                 (y >= 8 && y < 58 && x >= 166 && x < 337));
    g->drag = false;
    g->last_x = g->start_x = x;
    g->last_y = g->start_y = y;
  }
  if (!g->captured || !c->enabled || g->start_y < 64)
    return g->captured;
  if (abs(x - g->start_x) + abs(y - g->start_y) > 9)
    g->drag = true;
  if (g->drag) {
    if (g->start_x >= 432)
      atomic_fetch_add(&c->zoom_dy, g->last_y - y);
    else {
      atomic_fetch_add(&c->dx, x - g->last_x);
      atomic_fetch_add(&c->dy, y - g->last_y);
    }
    g->last_x = x;
    g->last_y = y;
  }
  return true;
}
void cloud_touch(esp_gsp_handle_t ui, int32_t x, int32_t y, bool pressed,
                 void *ctx) {
  cloud_t *c = ctx;
  if (c && !c->pinch.active)
    gesture(c, &c->panel, x, y, pressed);
}
bool cloud_pointer(cloud_t *c, int x, int y, bool pressed) {
  return c && gesture(c, &c->usb, x, y, pressed);
}
static int plot_bottom(const cloud_t *c) {
  return c->metric == PEAK ? FFT_TOP - 4 : BOTTOM;
}
static float limit_zoom(float x) { return fminf(8.f, fmaxf(.5f, x)); }
bool cloud_pinch(esp_gsp_handle_t ui, const esp_gsp_pinch_event_t *event,
                 void *ctx) {
  cloud_t *c = ctx;
  if (!c || !event)
    return false;
  if (event->phase == ESP_GSP_PINCH_END ||
      event->phase == ESP_GSP_PINCH_CANCEL) {
    c->pinch.active = false;
    c->panel = (gesture_t){0};
    return true;
  }
  if (!c->enabled)
    return false;
  float x = event->center_x - 240,
        y = event->center_y - 64 - (plot_bottom(c) + Y0) * .5f;
  if (event->phase == ESP_GSP_PINCH_BEGIN) {
    if (event->center_x < 16 || event->center_x >= 464 ||
        event->center_y < 104 || event->center_y >= 308)
      return false;
    c->pinch.active = true;
    c->pinch.x = x;
    c->pinch.y = y;
    c->pinch.zoom = c->zoom;
    c->pinch.pan_x = c->pan_x;
    c->pinch.pan_y = c->pan_y;
    c->panel = (gesture_t){0};
    c->tap = c->dx = c->dy = c->zoom_dy = 0;
    return true;
  }
  if (!c->pinch.active || event->phase != ESP_GSP_PINCH_UPDATE)
    return false;
  /* The point beneath the initial centroid must land at the new centroid.
   * Relative scale belongs to BEGIN, not to the previous update. */
  c->zoom = limit_zoom(c->pinch.zoom * event->relative_scale_q16 /
                       ESP_GSP_SCALE_Q16_ONE);
  float ratio = c->zoom / c->pinch.zoom;
  c->pan_x = x + (c->pinch.pan_x - c->pinch.x) * ratio;
  c->pan_y = y + (c->pinch.pan_y - c->pinch.y) * ratio;
  c->dirty = true;
  return true;
}
void cloud_draw(const esp_gsp_canvas_surface_t *s, void *ctx) {
  cloud_t *c = ctx;
  for (unsigned row = 0; row < s->height; row++) {
    uint8_t *line = (uint8_t *)s->pixels + row * s->stride_bytes;
    unsigned pair = 0;
    for (unsigned col = 0; col < s->width; col++) {
      unsigned i = (s->y + row) * W + s->x + col;
      if (!col || !(i & 1))
        pair = c && i < W * H ? atomic_load_explicit(&c->front[i / 2],
                                                     memory_order_relaxed)
                              : BG * 65537u;
      uint16_t color = pair >> ((i & 1) * 16);
      if (s->pixel_format == ESP_GSP_CANVAS_PIXEL_RGB565)
        memcpy(line + 2 * col, &color, 2);
      else {
        line[3 * col] = (color >> 8) & 248;
        line[3 * col + 1] = (color >> 3) & 252;
        line[3 * col + 2] = (color << 3) & 248;
      }
    }
  }
}
static void pixel(cloud_t *c, int x, int y, uint16_t color) {
  if ((unsigned)x < W && (unsigned)y < H &&
      (!c->clip_bottom || (y >= Y0 && y < c->clip_bottom)))
    c->back[y * W + x].color = color;
}
static void line(cloud_t *c, int x, int y, int X, int Y, uint16_t color) {
  int dx = abs(X - x), dy = -abs(Y - y), sx = X > x ? 1 : -1,
      sy = Y > y ? 1 : -1, err = dx + dy;
  for (;;) {
    pixel(c, x, y, color);
    if (x == X && y == Y)
      break;
    int twice = 2 * err;
    if (twice >= dy) {
      err += dy;
      x += sx;
    }
    if (twice <= dx) {
      err += dx;
      y += sy;
    }
  }
}
static vec_t project(const camera_t *v, float x, float y, float z) {
  float u = x * v->ca - y * v->sa, w = x * v->sa + y * v->ca;
  return (vec_t){v->cx + v->scale * u,
                 v->cy - v->scale * (w * v->se + z * v->ce),
                 v->scale * (-w * v->ce + z * v->se)};
}
static camera_t camera(cloud_t *c, unsigned n) {
  int32_t lo[3], hi[3];
  memcpy(hi, c->dots[0].xyz, sizeof hi);
  memcpy(lo, hi, sizeof lo);
  for (unsigned i = 1; i < n; i++)
    for (int k = 0; k < 3; k++) {
      int x = c->dots[i].xyz[k];
      if (x < lo[k])
        lo[k] = x;
      if (x > hi[k])
        hi[k] = x;
    }
  camera_t v = {.ca = cosf(c->yaw),
                .sa = sinf(c->yaw),
                .ce = cosf(c->elevation),
                .se = sinf(c->elevation)};
  v.origin = (vec_t){(hi[0] + (float)lo[0]) * .5f, (hi[1] + (float)lo[1]) * .5f,
                     (hi[2] + (float)lo[2]) * .5f};
  vec_t r = {hi[0] - v.origin.x, hi[1] - v.origin.y, hi[2] - v.origin.z};
  v.radius = r;
  float a = fabsf(v.ca), b = fabsf(v.sa);
  float w = 2 * (r.x * a + r.y * b),
        h = 2 * ((r.x * b + r.y * a) * fabsf(v.se) + r.z * v.ce);
  int bottom = plot_bottom(c);
  v.scale =
      fminf((W - 30) / fmaxf(w, 1000), (bottom - Y0 - 14) / fmaxf(h, 500));
  v.scale *= c->zoom;
  float limit_x = (W + w * v.scale) * .5f - 38,
        limit_y = (bottom - Y0 + h * v.scale) * .5f - 24;
  c->pan_x = fminf(limit_x, fmaxf(-limit_x, c->pan_x));
  c->pan_y = fminf(limit_y, fmaxf(-limit_y, c->pan_y));
  v.cx = W * .5f + c->pan_x;
  v.cy = (bottom + Y0) * .5f + c->pan_y;
  v.depth = 32760.f / fmaxf(1.f, v.scale * (r.x + r.y + r.z));
  return v;
}
static void glyph(cloud_t *c, int x, int y, unsigned ch, uint16_t color) {
  /* Tiny annotations rotate with the axes. */
  static const uint16_t dots[] = {0x5aad, 0x5a92, 0x72a7, 0x7b6f, 0x7bef,
                                  0x4b75, 0x2492, 0x73e7, 0x5bc9, 0x7bc9};
  for (int i = 0; i < 15; i++)
    if (dots[ch] & (1u << (14 - i))) {
      int u = x - 3 + 2 * (i % 3), v = y - 5 + 2 * (i / 3);
      for (int a = 0; a < 2; a++)
        for (int b = 0; b < 2; b++)
          pixel(c, u + a, v + b, color);
    }
}
static void grid(cloud_t *c, camera_t v) {
  vec_t r = v.radius;
  for (int i = -5; i <= 5; i++) {
    float x = r.x * i * .2f;
    vec_t a = project(&v, x, -r.y, -r.z), b = project(&v, x, r.y, -r.z);
    line(c, a.x, a.y, b.x, b.y, RGB(0x203347));
  }
  for (int i = -2; i <= 2; i++) {
    float y = r.y * i * .5f;
    vec_t a = project(&v, -r.x, y, -r.z), b = project(&v, r.x, y, -r.z);
    line(c, a.x, a.y, b.x, b.y, RGB(0x203347));
  }
  v.cx = W * .5f;
  v.scale = 20;
  v.cy = c->metric == PEAK ? FFT_TOP - 31 : BOTTOM - 32;
  const vec_t dirs[] = {project(&v, 1, 0, 0), project(&v, 0, 1, 0),
                        project(&v, 0, 0, 1)};
  const uint16_t colors[] = {RGB(0xff895c), RGB(0x50e6c0), RGB(0x6bb3ff)};
  for (int i = 0; i < 3; i++) {
    float u = dirs[i].x - W / 2, vv = dirs[i].y - v.cy;
    if (u * u + vv * vv < 25)
      continue;
    line(c, 36, v.cy, 36 + u, v.cy + vv, colors[i]);
    glyph(c, 36 + u * 1.34f, v.cy + vv * 1.34f, i, colors[i]);
  }
}
static int metric(const wm_dot_t *p, enum cloud_metric m) {
  switch (m) {
  case FEED:
    return p->feed;
  case LEVEL:
    return p->rms10;
  case PEAK:
    return p->hz ? p->hz : WM_MAP_MUTE;
  default:
    return p->s10;
  }
}
/* Bound the scale with percentiles so a single transient stays visible
 * without desaturating the entire path. Histogram bins are in displayed units.
 */
static void legend(cloud_t *c, unsigned n, cloud_info_t *out) {
  int bins[101] = {0}, valid = 0;
  int unit = c->metric == FEED ? 100 : c->metric == PEAK ? 100 : 10;
  int base = c->metric == LEVEL ? -960 : 0;
  for (unsigned i = 0; i < n; i++) {
    int v = metric(&c->dots[i], c->metric);
    if (v == WM_MAP_MUTE)
      continue;
    bins[bound((v - base + unit / 2) / unit, 0, 100)]++;
    valid++;
  }
  int l = 0, h = 100, cut = valid / 50;
  while (l < 100 && cut >= bins[l])
    cut -= bins[l++];
  cut = valid / 50;
  while (h > 0 && cut >= bins[h])
    cut -= bins[h--];
  if (c->metric == PEAK) {
    l = 0;
    h = bound(((h + 4) / 5) * 5, 5, 80);
  }
  if (c->metric == FEED) {
    l = 0;
    h = ((h + 4) / 5) * 5;
  }
  if (c->metric == SPINDLE && l > 0 && l == h)
    l--;
  if (!valid) {
    l = 0;
    h = 1;
  }
  if (h < l + 4)
    h = l + 4;
  c->low = l * unit + base;
  c->high = h * unit + base;
  int div = c->metric == SPINDLE || c->metric == LEVEL ? 10 : 1;
  snprintf(out->low, sizeof out->low, "%d", c->low / div);
  snprintf(out->high, sizeof out->high, "%d%s", c->high / div,
           c->metric == PEAK && h == 80 ? "" : "+");
  if (!valid)
    out->low[0] = out->high[0] = 0;
  for (int x = 0; x < SCALE_W; x++)
    for (int y = 17; y < 24; y++)
      pixel(c, x + SCALE_X, y,
            valid ? c->colors[x * 255 / (SCALE_W - 1)] : GRAY);
}
static void spectrum(cloud_t *c, unsigned idx) {
  uint8_t bands[WM_BANDS];
  bool ok = c->dots[idx].rms10 != WM_MAP_MUTE;
  if (ok && c->loaded)
    ok = wm_history_bands(c->loaded, idx, bands);
  else if (ok && c->example)
    memcpy(bands,
           c->asset + 4 + c->demo_count * sizeof(wm_dot_t) + idx * WM_BANDS,
           WM_BANDS);
  else if (ok)
    ok = wm_map_bands(idx + c->span.first, bands);
  int y = H - 8;
  for (int r = 0; r <= 48; r += 16)
    line(c, 31, y - r, 416, y - r, RGB(0x26384d));
  for (int i = 0; i <= 8; i += 2)
    line(c, 32 + i * 48, y - 48, 32 + i * 48, y + 2, RGB(0x354659));
  glyph(c, 19, y - 6, 3, GRAY);
  glyph(c, 428, y - 6, 4, GRAY);
  glyph(c, 438, y - 6, 5, GRAY);
  if (!ok)
    return;
  for (int i = 0; i < WM_BANDS; i++) {
    int h = (bands[i] + 1) / 2;
    int x = 32 + i * 4;
    for (int col = x; col < x + 3; col++)
      if (h)
        line(c, col, y - h, col, y - 1, c->colors[bands[i] * 255 / 96]);
  }
  unsigned hz = c->dots[idx].hz;
  if (hz) {
    int x = 32 + hz * 384 / 8000;
    line(c, x, y - 51, x, y + 2, RGB(0xffffff));
  }
}
static void number(char *dst, size_t len, int32_t um) {
  int mm100 = (int)(((int64_t)um + (um < 0 ? -5 : 5)) / 10);
  snprintf(dst, len, "%s%d.%02d", mm100 < 0 ? "-" : "", abs(mm100) / 100,
           abs(mm100) % 100);
}
static void details(const wm_dot_t *p, cloud_info_t *out, bool machine) {
  char x[14], y[14], z[14];
  number(x, sizeof x, p->xyz[0]);
  number(y, sizeof y, p->xyz[1]);
  number(z, sizeof z, p->xyz[2]);
  snprintf(out->coords, sizeof out->coords, "%sX %s    Y %s    Z %s   mm",
           machine ? "MCS " : "", x, y, z);
  int v = metric(p, out->metric);
  char *s = out->reading;
  size_t len = sizeof out->reading;
  if (v == WM_MAP_MUTE)
    snprintf(s, len, "无数据");
  else if (out->metric == PEAK)
    snprintf(s, len, "主峰 %d Hz", v);
  else if (out->metric == FEED)
    snprintf(s, len, "%d mm/min", v);
  else if (out->metric == SPINDLE)
    snprintf(s, len, "主轴 %s%d.%d%%", v < 0 ? "-" : "", abs(v) / 10,
             abs(v) % 10);
  else
    snprintf(s, len, "%s%d.%d dBFS", v < 0 ? "-" : "", abs(v) / 10,
             abs(v) % 10);
}
static void render(cloud_t *c, cloud_info_t *out, int tap) {
  unsigned n = out->count;
  for (int i = 0; i < W * H; i++)
    c->back[i] = (pixel_t){BG, INT16_MIN};
  if (n) {
    camera_t v = camera(c, n);
    legend(c, n, out);
    c->clip_bottom = plot_bottom(c) + 3;
    grid(c, v);
    int best = INT32_MIN, dist = 16 * 16, front = INT32_MIN;
    unsigned chosen = c->picked - c->span.first;
    bool pick_max = c->hot || chosen >= n;
    if (chosen >= n)
      chosen = 0;
    int px = (tap & 1023) - 16, py = (tap >> 10) - 64;
    int max_y = c->metric == PEAK ? FFT_TOP : BOTTOM + 3;
    bool pick_near = tap && py >= Y0 && py < max_y;
    int radius = c->zoom >= 4 ? 3 : n < 3000 || c->zoom >= 1.65f ? 2 : 1;
    for (unsigned i = 0; i < n; i++) {
      wm_dot_t *p = &c->dots[i];
      vec_t pt = project(&v, p->xyz[0] - v.origin.x, p->xyz[1] - v.origin.y,
                         p->xyz[2] - v.origin.z);
      int x = (int)(pt.x + .5f), y = (int)(pt.y + .5f),
          z = bound((int)(pt.z * v.depth), -32767, 32767);
      int value = metric(p, c->metric);
      if (pick_max && value > best) {
        chosen = i;
        best = value;
      }
      if (pick_near && x >= 0 && x < W && y >= Y0 && y < max_y) {
        int d = (x - px) * (x - px) + (y - py) * (y - py);
        if (d < dist || (d == dist && z >= front)) {
          chosen = i;
          dist = d;
          front = z;
          pick_max = false;
        }
      }
      uint16_t rgb =
          value == WM_MAP_MUTE
              ? GRAY
              : c->colors[bound((value - c->low) * 255 / (c->high - c->low), 0,
                                255)];
      if (x < radius || x >= W - radius || y < Y0 + radius ||
          y >= max_y - radius)
        continue;
      for (int j = -radius; j <= radius; j++)
        for (int k = -radius; k <= radius; k++) {
          if (j * j + k * k > radius * radius + 1)
            continue;
          pixel_t *cell = &c->back[(y + j) * W + x + k];
          if (z >= cell->depth)
            *cell = (pixel_t){rgb, z};
        }
    }
    c->picked = c->span.first + chosen;
    c->hot = false;
    const wm_dot_t *p = &c->dots[chosen];
    vec_t pt = project(&v, p->xyz[0] - v.origin.x, p->xyz[1] - v.origin.y,
                       p->xyz[2] - v.origin.z);
    for (int y = -9; y <= 9; y++)
      for (int x = -9; x <= 9; x++) {
        int d = x * x + y * y;
        if (d >= 25 && d <= 72)
          pixel(c, (int)(pt.x + .5f) + x, (int)(pt.y + .5f) + y,
                d >= 36 && d <= 56 ? 65535 : BG);
      }
    /* A narrow vertical rail supports one-handed zoom. */
    for (int y = Y0; y < plot_bottom(c); y++)
      for (int x = 430; x < W; x++) {
        pixel_t *p = &c->back[y * W + x];
        if (p->color != BG)
          p->color = ((p->color >> 2) & 0x39e7) + RGB(0x081018);
      }
    int track = plot_bottom(c) - Y0 - 38;
    int thumb = Y0 + 19 + (int)((3 - log2f(c->zoom)) * .25f * track);
    line(c, 438, Y0 + 19, 438, Y0 + 19 + track, RGB(0x37546a));
    for (int k = -2; k <= 2; k++)
      line(c, 434, thumb + k, 442, thumb + k, RGB(0x50e6c0));
    line(c, 434, Y0 + 10, 442, Y0 + 10, RGB(0x99aec2));
    line(c, 438, Y0 + 6, 438, Y0 + 14, RGB(0x99aec2));
    line(c, 434, plot_bottom(c) - 9, 442, plot_bottom(c) - 9, RGB(0x99aec2));
    c->clip_bottom = 0;
    if (c->metric == PEAK)
      spectrum(c, chosen);
    details(p, out, c->span.machine);
  } else
    snprintf(out->coords, sizeof out->coords, "%s",
             out->failed ? "内存不足" : "等待刀路采样");
  for (int i = 0; i < W * H; i += 2) {
    uint32_t pair = c->back[i].color | ((uint32_t)c->back[i + 1].color << 16);
    atomic_store_explicit(&c->front[i / 2], pair, memory_order_relaxed);
  }
}
void cloud_history(cloud_t *c, unsigned id, unsigned n, unsigned tool,
                   bool machine) {
  if (!c || c->saved == id)
    return;
  c->saved = id;
  c->saved_n = n;
  c->saved_tool = tool;
  c->saved_machine = machine;
  cloud_reset(c);
}
bool cloud_update(cloud_t *c, uint32_t ms, bool offline, cloud_info_t *info) {
  if (!c)
    return false;
  int dx = atomic_exchange(&c->dx, 0), dy = atomic_exchange(&c->dy, 0);
  int tap = atomic_exchange(&c->tap, 0);
  int zoom_dy = atomic_exchange(&c->zoom_dy, 0);
  if (zoom_dy) {
    float z = limit_zoom(c->zoom * exp2f(bound(zoom_dy, -500, 500) / 72.f));
    c->pan_x *= z / c->zoom;
    c->pan_y *= z / c->zoom;
    c->zoom = z;
    c->dirty = true;
  }
  wm_span_t latest = wm_map_span(0);
  if (!c->saved && tap && (tap >> 10) < 64 && latest.segments > 1) {
    uint32_t shown = c->browse ? c->browse : latest.serial;
    c->browse = (shown > latest.serial - latest.segments + 1) ? shown - 1 : 0;
  }
  if (c->browse && (c->browse > latest.serial ||
                    c->browse <= latest.serial - latest.segments))
    c->browse = 0;
  wm_span_t s = c->browse ? wm_map_span(c->browse) : latest;
  if (c->saved)
    s = (wm_span_t){.tool = c->saved_tool,
                    .first = 1,
                    .end = c->saved_n + 1,
                    .machine = c->saved_machine};
  bool example =
      !c->saved && offline && !s.serial && s.tool >= 0 && c->demo_count;
  if (example)
    s = (wm_span_t){.first = 1, .end = 1 + c->demo_count, .tool = 1};
  bool change = c->saved != c->loaded || example != c->example ||
                s.serial != c->span.serial || s.tool != c->span.tool;
  bool changed = change || s.generation != c->span.generation;
  if (!c->dirty && !dx && !dy && !tap && !change &&
      (!changed || ms - c->last_refresh < 500))
    return false;
  if (changed) {
    if (c->saved) {
      if (!wm_history_points(c->saved, c->dots, c->saved_n))
        return false;
    } else if (example)
      memcpy(c->dots, c->asset + 4, c->demo_count * sizeof(wm_dot_t));
    else if (s.end > s.first && !wm_map_copy(s.first, s.end - s.first, c->dots))
      return false;
    if (change) {
      c->picked = 0;
      c->zoom = 1;
      c->pan_x = c->pan_y = 0;
    }
    c->loaded = c->saved;
    c->span = s;
    c->example = example;
    c->last_refresh = ms;
  }
  c->yaw += dx * .012f;
  c->elevation = fminf(1.5707f, fmaxf(-1.5707f, c->elevation + dy * .012f));
  *info = (cloud_info_t){.tool = s.tool,
                         .count = s.end - s.first,
                         .zoom10 = (unsigned)(c->zoom * 10 + .5f),
                         .example = example,
                         .failed = s.tool < 0,
                         .previous = c->browse != 0,
                         .metric = c->metric};
  render(c, info, tap);
  c->dirty = false;
  return true;
}
