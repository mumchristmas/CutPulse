#include "dashboard.h"
#include "cloud.h"
#include "history.h"
#include "nayuki/qrcodegen.h"
#include "poll_editor.h"
#define GSP_BUNDLE_ENABLE_RAW_IDS 1
#include "bundle_gsp.h"
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define B(name) GSP_DASH_BIND_##name
#define RGB(x)                                                                 \
  ((((uint32_t)(x) >> 8) & 0xf800u) | (((uint32_t)(x) >> 5) & 0x7e0u) |        \
   (((uint32_t)(x) >> 3) & 31u))
#ifdef ESP_PLATFORM
#include "esp_app_desc.h"
#define WM_VERSION esp_app_get_description()->version
#endif
#define NELTS(a) (sizeof(a) / sizeof((a)[0]))
#define TICK_MS 100
enum page { LOAD, AUDIO, MAP, LINK };
typedef struct {
  int16_t peak[WM_AXES], load[WM_AXES];
  int tool, rpm, feed, line;
} replay_t;
static const replay_t replay[] = {
#include "demo.inc"
};
static const int32_t feed_demo[][WM_FEED_SLOTS] = {
#include "demo_feed.inc"
};
_Static_assert(NELTS(feed_demo) == NELTS(replay), "align recorded feed");
static const uint16_t palette[] = {RGB(0x172433), RGB(0x18293c), RGB(0x235573),
                                   RGB(0x278497), RGB(0x32b2a3), RGB(0x74d69f),
                                   RGB(0xc8df90), RGB(0xffd377), RGB(0xffa04b),
                                   RGB(0xfc6438), RGB(0xf64347)};
static const uint16_t axes[] = {B(AXIS0), B(AXIS1), B(AXIS2),
                                B(AXIS3), B(AXIS4), B(AXIS5)};
_Static_assert(NELTS(axes) == WM_AXES, "load labels");
static const uint16_t panels[] = {B(PRIMARY), B(SOUND), B(MAPVIEW), B(NETWORK)};
static const uint16_t nav_bg[] = {B(LOAD_BG), B(AUDIO_BG), B(MAP_BG),
                                  B(LINK_BG)};
static const uint16_t nav_fg[] = {B(LOAD_FG), B(AUDIO_FG), B(MAP_FG),
                                  B(LINK_FG)};

struct dashboard {
  esp_gsp_handle_t ui;
  void *timer;
  dashboard_source_t source;
  wm_metrics_t view;
  enum page page;
  wm_editor_t edit;
  wm_nearby_t suggestions;
  bool waiting_search;
  uint32_t search_deadline;
  const char *search_notice;
  int suggestion;
  uint32_t saved_until;
  bool demo, web_panel, web_changed;
  wm_access_t web;
  atomic_uint qr[29];
  atomic_bool qr_ready;
  unsigned demo_ticks;
  /* GSP draw runs independently. A column is read as one packed value. */
  atomic_uint heat[WM_COLUMNS];
  atomic_uint curve[360];
  int32_t feed_samples[WM_COLUMNS * WM_FEED_SLOTS];
  uint8_t path[360];
  bool preview;
  uint32_t session;
  unsigned hz;
  atomic_uint water_end, water[WM_BLOCKS][WM_BANDS / 4];
  uint16_t colors[97];
  cloud_t *cloud;
  cloud_info_t map;
  bool history;
  wm_history_t hist;
  wm_recorder_t batch;
  char labels[160][64];
  uint32_t marks[160];
  atomic_int error;
  atomic_uint ticks;
  bool retry_render;
};
static void check(dashboard_t *d, esp_gsp_err_t e) {
  if (e == ESP_GSP_ERR_TIMEOUT)
    d->retry_render = true;
  if (e != ESP_GSP_OK && d->error != e) {
    d->error = e;
    fprintf(stderr, "dashboard error %d\n", (int)e);
  }
}
static void label(dashboard_t *d, unsigned key, const char *format, ...) {
  if (key >= NELTS(d->labels)) {
    check(d, ESP_GSP_ERR_INVALID_ARG);
    return;
  }
  char buf[64];
  va_list args;
  va_start(args, format);
  int n = vsnprintf(buf, sizeof buf, format, args);
  va_end(args);
  if (n < 0 || n >= (int)sizeof buf) {
    check(d, ESP_GSP_ERR_INVALID_ARG);
    return;
  }
  if (!strcmp(d->labels[key], buf))
    return;
  esp_gsp_err_t e = esp_gsp_set_text(d->ui, key, buf);
  if (e == ESP_GSP_OK)
    memcpy(d->labels[key], buf, n + 1);
  check(d, e);
}
static void mark(dashboard_t *d, unsigned key, unsigned v, bool color) {
  if (key >= NELTS(d->marks)) {
    check(d, ESP_GSP_ERR_INVALID_ARG);
    return;
  }
  if (d->marks[key] == v + 1)
    return;
  esp_gsp_err_t e = color ? esp_gsp_set_color(d->ui, key, v)
                          : esp_gsp_set_visible(d->ui, key, v);
  if (e == ESP_GSP_OK)
    d->marks[key] = v + 1;
  check(d, e);
}
#define show(d, k, v) mark(d, k, v, false)
#define tint(d, k, v) mark(d, k, RGB(v), true)

static inline void put(const esp_gsp_canvas_surface_t *s, uint8_t *line,
                       unsigned x, uint16_t c) {
  if (s->pixel_format == ESP_GSP_CANVAS_PIXEL_RGB565)
    memcpy(line + x * 2, &c, 2);
  else {
    line[x * 3] = (c >> 8) & 0xf8;
    line[x * 3 + 1] = (c >> 3) & 0xfc;
    line[x * 3 + 2] = (c << 3) & 0xf8;
  }
}
/* F shares the 30 s horizontal scale with the seven heatmap rows. The line
 * uses the latest feed per 100 ms and allows extra spacing for a 1 Hz base. */
static int32_t feed_at(const dashboard_t *d, unsigned x, unsigned sub) {
  if (d->demo)
    return feed_demo[d->demo_ticks / 5 + x][sub];
  if (d->view.state != WM_RX)
    return -1;
  uint32_t last = d->view.now_ms / WM_STEP_MS + 1;
  unsigned age = WM_COLUMNS - 1 - x;
  if (last <= age)
    return -1;
  uint32_t slot = last - age;
  const wm_peak_t *p = &d->view.load.history[slot % WM_COLUMNS];
  if (p->slot != slot || !(p->available & (1u << sub)))
    return -1;
  return p->feed[sub];
}
static bool update_curve(dashboard_t *d) {
  uint32_t top = 0;
  for (unsigned i = 0; i < WM_COLUMNS * WM_FEED_SLOTS; i++) {
    int32_t f = feed_at(d, i / WM_FEED_SLOTS, i % WM_FEED_SLOTS);
    if (f > 0 && (uint32_t)f > top)
      top = f;
    d->feed_samples[i] = f;
  }
  uint32_t step = top > 2000 ? 1000 : top > 500 ? 500 : 100;
  top = top ? ((top + step - 1) / step) * step : step;
  if (!d->demo && d->view.state != WM_RX)
    label(d, B(SCALE), "--");
  else if (top >= 100000)
    label(d, B(SCALE), "%uk", (unsigned)(top / 1000));
  else
    label(d, B(SCALE), "%u", (unsigned)top);
  memset(d->path, 0, sizeof d->path);
  int steps = !d->demo && d->view.settings.base == 1 ? 11 : 6;
  int prev = -1, x0 = 0, y0 = 0;
  for (int i = 0; i < WM_COLUMNS * WM_FEED_SLOTS; i++) {
    int32_t f = d->feed_samples[i];
    if (f < 0)
      continue;
    int x = (i * 6 + 3) / 5;
    int y = 1 + (int)(((uint64_t)f * 49 + top / 2) / top);
    if (prev >= 0 && i - prev <= steps) {
      for (int k = x0 + 1; k < x; k++)
        d->path[k] = y0 + (y - y0) * (k - x0) / (x - x0);
    }
    d->path[x] = y;
    prev = i;
    x0 = x;
    y0 = y;
  }
  bool changed = false;
  for (int x = 0; x < 360; x++) {
    int h = d->path[x], lo = h, hi = h;
    if (h) {
      for (int i = -1; i <= 1; i += 2) {
        int neighbor = x + i >= 0 && x + i < 360 ? d->path[x + i] : 0;
        if (!neighbor)
          continue;
        int mid = (neighbor + h) / 2;
        if (mid < lo)
          lo = mid;
        if (mid > hi)
          hi = mid;
      }
    }
    unsigned bits = lo | (hi << 8);
    if (d->curve[x] != bits) {
      d->curve[x] = bits;
      changed = true;
    }
  }
  return changed;
}
static void draw_heat(const esp_gsp_canvas_surface_t *s, void *ctx) {
  dashboard_t *d = ctx;
  for (unsigned x = 0; x < s->width; x++) {
    unsigned u = x + s->x, col = u / 6;
    uint32_t bits = atomic_load_explicit(&d->heat[col], memory_order_relaxed);
    uint32_t curve = atomic_load_explicit(&d->curve[u], memory_order_relaxed);
    int lo = curve & 255, hi = curve >> 8;
    for (unsigned y = 0; y < s->height; y++) {
      int v = s->y + y;
      uint16_t c = RGB(0x0a1018);
      if (v < 55) {
        int h = 52 - v;
        if (h >= 1 && h <= 50)
          c = h == 1 || h == 25 || h == 50 ? RGB(0x213349) : RGB(0x101e2c);
        if (lo && h >= lo - 1 && h <= hi + 1)
          c = RGB(0x82d1ff);
        else if (lo && h < lo && h >= 1)
          c = RGB(0x183e5a);
      } else if (v >= 62 && v < 119) {
        if (u % 6 != 5)
          c = palette[bits & 15];
      } else if (v >= 124) {
        unsigned row = (v - 124) / 25 + 1;
        if (row < WM_AXES && u % 6 != 5 && (v - 124) % 25 >= 3 &&
            (v - 124) % 25 < 22)
          c = palette[(bits >> (row * 4)) & 15];
      }
      put(s, (uint8_t *)s->pixels + y * s->stride_bytes, x, c);
    }
  }
}
/* Low to high dBFS. Store RGB565 once, not per pixel. */
static void waterfall_palette(dashboard_t *d) {
  static const uint32_t stops[] = {0x0c1625, 0x132540, 0x243777, 0x2b5cbc,
                                   0x2996d2, 0x23c8cf, 0x65e7bf, 0xf1dd72,
                                   0xffac4f, 0xff7147, 0xff483e, 0xfff0d0};
  for (unsigned v = 0; v <= 96; v++) {
    unsigned pos = v * (NELTS(stops) - 1), a = pos / 96,
             b = a + 1 < NELTS(stops) ? a + 1 : a, w = pos % 96;
    uint32_t c = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
      unsigned t = ((stops[a] >> shift) & 255) * (96 - w) +
                   ((stops[b] >> shift) & 255) * w;
      c |= (t / 96) << shift;
    }
    d->colors[v] = RGB(c);
  }
}
static void draw_meter(const esp_gsp_canvas_surface_t *s, void *ctx) {
  dashboard_t *d = ctx;
  unsigned end = atomic_load(&d->water_end);
  for (unsigned x = 0; x < s->width; x++) {
    unsigned age = WM_BLOCKS - 1 - (s->x + x) / 5;
    unsigned col = (end + WM_BLOCKS - 1 - age) % WM_BLOCKS;
    for (unsigned y = 0; y < s->height; y++) {
      unsigned v = s->y + y, b = WM_BANDS - 1 - v / 2;
      uint16_t c;
      if (end > age) {
        unsigned packed =
            atomic_load_explicit(&d->water[col][b / 4], memory_order_relaxed);
        c = d->colors[(packed >> ((b % 4) * 8)) & 255];
      } else
        c = v % 48 == 0 || v == 191 ? RGB(0x213349) : RGB(0x0d1927);
      put(s, (uint8_t *)s->pixels + y * s->stride_bytes, x, c);
    }
  }
}
static void batch_line(dashboard_t *d) {
  const wm_recorder_t *b = &d->batch;
  if (b->state == REC_RUNNING) {
    unsigned seconds = (d->view.now_ms - b->start_ms) / 1000;
    const char *state = d->view.state == WM_RX ? "记录中" : "等待重连";
    label(d, B(BATCH), "%s %02u:%02u  %u 帧", state, seconds / 60, seconds % 60,
          (unsigned)b->frames);
  } else if (b->state == REC_SAVING) {
    label(d, B(BATCH), "正在保存  %u 帧", (unsigned)b->frames);
  } else if (b->state == REC_SAVED && b->lost) {
    label(d, B(BATCH), "已保存 #%u  丢 %u 帧", (unsigned)b->job,
          (unsigned)b->lost);
  } else if (b->state == REC_SAVED && wm_history_maintaining()) {
    label(d, B(BATCH), "已保存 #%u  整理中", (unsigned)b->job);
  } else if (b->state == REC_SAVED) {
    label(d, B(BATCH), "已保存 #%u  %u 帧", (unsigned)b->job,
          (unsigned)b->frames);
  } else if (b->state == REC_EMPTY) {
    label(d, B(BATCH), "未收到数据  未保存");
  } else if (b->state == REC_FAILED) {
    label(d, B(BATCH), "保存失败  请检查存储");
  } else if (d->view.state == WM_RX) {
    label(d, B(BATCH), "实时预览  未记录");
  } else {
    label(d, B(BATCH), "负载火焰图    近 30 秒");
  }
}

static void headline(dashboard_t *d) {
  label(d, B(FWVERSION), "v%s", WM_VERSION);
  const wm_metrics_t *v = &d->view;
  bool live = v->state == WM_RX;
  if (live)
    d->demo = false;
  bool load = d->page == LOAD;
  const char *fault = wm_history_fault();
  bool recording = d->batch.state == REC_RUNNING;
  bool saving = d->batch.state == REC_SAVING;
  const char *text = saving                  ? "保存中"
                     : recording             ? (load ? "结束保存" : "记录中")
                     : d->demo               ? "退出演示"
                     : live && fault         ? fault
                     : live && load          ? "开始采集"
                     : live                  ? (v->moving ? "运行中" : "待命")
                     : v->state == WM_FULL   ? "缓存满"
                     : v->state < 0          ? "启动异常"
                     : v->state == WM_REPLAY ? "回放"
                     : v->state == WM_UNCONFIGURED ? "未配网"
                     : !v->wifi                    ? "连接中"
                                                   : "机床离线";
  label(d, B(STATUS), "%s", text);
  tint(d, B(BADGE_BG),
       saving          ? 0x754919
       : recording     ? 0xa03938
       : live && fault ? 0x982f32
       : d->demo       ? 0x71401a
       : live          ? 0x146356
       : v->state < 0  ? 0x982f32
                       : 0x212d3b);
  if (load)
    batch_line(d);
  if (!d->demo && !live) {
    label(d, B(TOOL), "");
    label(d, B(LINE), "");
  } else {
    const replay_t *r = &replay[WM_COLUMNS - 1 + d->demo_ticks / 5];
    int tool = d->demo ? r->tool : v->load.tool;
    int line = d->demo ? r->line : v->load.line;
    if (tool >= 0 && tool <= 999)
      label(d, B(TOOL), "T%d", tool);
    else
      label(d, B(TOOL), "T--");
    if (line >= 0 && line < 100000000)
      label(d, B(LINE), "N%d", line);
    else
      label(d, B(LINE), "N--");
  }
}
static void load_view(dashboard_t *d) {
  const wm_metrics_t *v = &d->view;
  const wm_load_t *m = &v->load;
  bool live = v->state == WM_RX;
  bool visible = live || d->demo;
  const unsigned start = d->demo_ticks / 5;
  const replay_t *r = &replay[start + WM_COLUMNS - 1];
  const int16_t *now = d->demo ? r->load : m->now10;
  show(d, B(WAIT), !visible && !wm_history_recording());
  if (!visible) {
    const char *s = v->state == WM_FULL ? "缓存已满  采集暂停"
                    : v->state < 0      ? "采集异常"
                    : !v->wifi          ? "请先连接网络"
                                        : "正在等待机床数据";
    label(d, B(REASON), "%s", s);
    label(d, B(SPINDLE), "--");
    label(d, B(RPM), "--");
    label(d, B(FEED), "--");
  } else {
    label(d, B(SPINDLE), "%.1f%%", now[0] / 10.);
    label(d, B(RPM), "%d", d->demo ? r->rpm : m->rpm);
    label(d, B(FEED), "%d", d->demo ? r->feed : m->feed);
  }
  for (int i = 1; i < WM_AXES; i++) {
    if (visible)
      label(d, axes[i], "%.1f", now[i] / 10.);
    else
      label(d, axes[i], "--");
  }
  bool dirty = update_curve(d);
  int peak = -1;
  uint32_t last = v->now_ms / WM_STEP_MS + 1;
  for (unsigned x = 0; x < WM_COLUMNS; x++) {
    unsigned age = WM_COLUMNS - 1 - x;
    uint32_t slot = last > age ? last - age : 0;
    const wm_peak_t *p = &m->history[slot % WM_COLUMNS];
    const int16_t *peaks =
        d->demo ? replay[start + x].peak
                : (live && slot && p->slot == slot ? p->max10 : NULL);
    if (peaks && peaks[0] > peak)
      peak = peaks[0];
    unsigned bits = 0;
    if (peaks)
      for (int i = 0; i < WM_AXES; i++) {
        int t = peaks[i];
        unsigned index = t <= 0 ? 1 : (t >= 400 ? 10 : 1 + t * 9 / 400);
        bits |= index << (4 * i);
      }
    if (d->heat[x] != bits) {
      d->heat[x] = bits;
      dirty = true;
    }
  }
  if (peak >= 0)
    label(d, B(AXIS0), "%.1f", peak / 10.);
  else
    label(d, B(AXIS0), "--");
  if (dirty)
    check(d, esp_gsp_canvas_invalidate(d->ui, B(HEAT)));
}
static void update_waterfall(dashboard_t *d, const wm_audio_t *a) {
  bool dirty = false;
  if (d->session != a->session) {
    d->session = a->session;
    d->water_end = 0;
    d->hz = 0;
    dirty = true;
  }
  unsigned first = d->water_end + 1;
  if (a->frames >= WM_BLOCKS && first <= a->frames - WM_BLOCKS)
    first = a->frames - WM_BLOCKS + 1;
  for (unsigned n = first; n <= a->frames; n++) {
    wm_spectrum_t f;
    if (!d->source.spectrum(d->session, n, &f))
      break;
    unsigned col = (n - 1) % WM_BLOCKS;
    for (unsigned k = 0; k < WM_BANDS / 4; k++) {
      uint32_t p;
      memcpy(&p, f.bands + 4 * k, 4);
      atomic_store_explicit(&d->water[col][k], p, memory_order_relaxed);
    }
    d->water_end = n;
    d->hz = f.hz;
    dirty = true;
  }
  if (dirty)
    check(d, esp_gsp_canvas_invalidate(d->ui, B(METER)));
}
static void audio_view(dashboard_t *d) {
  const wm_audio_t *a = &d->view.audio;
  bool auto_run = d->batch.state == REC_RUNNING ||
                  (a->listening && !a->preview && !a->testing);
  update_waterfall(d, a);
  const char *state = a->fault           ? "故障"
                      : a->spectrum_full ? "频谱满"
                      : a->clipped       ? "削波"
                      : a->testing       ? "测试中"
                      : auto_run         ? "加工监听"
                      : d->preview       ? "实时预览"
                                         : "已暂停";
  label(d, B(MICSTATE), "%s", state);
  if (a->blocks) {
    label(d, B(LEVEL), "%.1f", a->level10[(a->blocks - 1) % WM_BLOCKS] / 10.);
    label(d, B(PEAK), "峰值 %.1f dBFS", a->peak10 / 10.);
  } else {
    label(d, B(LEVEL), "--");
    label(d, B(PEAK), "峰值 --");
  }
  if (d->hz)
    label(d, B(FREQUENCY), "%u", d->hz);
  else
    label(d, B(FREQUENCY), "--");
  label(d, B(EVENTS), "声音事件  %u", (unsigned)a->events);
  if (a->recorded_blocks)
    label(d, B(CLIP), "最近  %.1f 秒", a->recorded_blocks / 10.);
  else
    label(d, B(CLIP), "未触发");
  label(d, B(PAUSELABEL), "%s",
        a->fault     ? "设备异常"
        : auto_run   ? "记录中"
        : a->testing ? "测试中"
        : d->preview ? "暂停预览"
                     : "继续预览");
  if (a->testing)
    label(d, B(MICLABEL), "%.1f 秒",
          (a->blocks < WM_BLOCKS ? WM_BLOCKS - a->blocks : 0) / 10.);
  else
    label(d, B(MICLABEL), "%s",
          a->fault    ? "设备异常"
          : !a->ready ? "正在准备"
          : auto_run  ? "加工中"
                      : "8 秒测试");
}
static void edit_view(dashboard_t *d) {
  static const uint16_t bg[] = {B(EDIT0_BG), B(EDIT1_BG), B(EDIT2_BG),
                                B(EDIT3_BG), B(EDIT4_BG), B(EDIT5_BG)};
  static const uint16_t text[] = {B(VAL0), B(VAL1), B(VAL2),
                                  B(VAL3), B(VAL4), B(VAL5)};
  const wm_editor_t *e = &d->edit;
  unsigned bad;
  wm_settings_t s;
  bool valid = wm_editor_parse(e, &s, &bad);
  for (unsigned i = 0; i < WM_FIELDS; i++) {
    label(d, text[i], "%s", *e->digits[i] ? e->digits[i] : "_");
    tint(d, bg[i],
         (!valid && bad == i) ? 0x952f37
         : i == e->field      ? 0x116653
                              : 0x131f2d);
  }
  tint(d, B(ADAPTIVE_BG), e->fixed ? 0x131f2d : 0x116653);
  tint(d, B(FIXEDRATE_BG), e->fixed ? 0x116653 : 0x131f2d);
  show(d, B(NEXTPEER),
       d->suggestions.count > 1 || (d->suggestions.count && d->suggestion < 0));
  label(d, B(PEERTEXT), "%s", d->suggestion < 0 ? "切换机床" : "下一台");
  if (e->saving)
    label(d, B(POLICY), "正在保存");
  else if (e->error == WM_BUSY)
    label(d, B(POLICY), "记录中仅可调整采样率");
  else if (e->error)
    label(d, B(POLICY), "设置保存失败  请稍后重试");
  else if (!valid)
    label(d, B(POLICY), "%s",
          bad < 4                ? "请填写有效的机床 IP 地址"
          : bad == WM_PORT_FIELD ? "端口应为 1 至 65535"
                                 : "采样率应为 1 至 20 Hz");
  else if (d->suggestion >= 0 &&
           !memcmp(s.ip, d->suggestions.peers[d->suggestion].ip, 4)) {
    const char *sn = d->suggestions.peers[d->suggestion].sn;
    label(d, B(POLICY), "机床 %d/%u   尾号 %s", d->suggestion + 1,
          d->suggestions.count, sn + strlen(sn) - 4);
  } else if (s.fixed)
    label(d, B(POLICY), "全程固定  %u Hz", s.base);
  else
    label(d, B(POLICY), "空闲 %u Hz    加工 %u Hz    变化 %u Hz",
          wm_target_hz(&s, false, false), s.base, wm_target_hz(&s, true, true));
}
/* Snapshot candidates on entry. Never overwrite digits while the user is
 * editing. */
static void choose_peer(dashboard_t *d, int index) {
  wm_settings_t s = d->view.settings;
  s.port = wm_defaults().port;
  memcpy(s.ip, d->suggestions.peers[index].ip, 4);
  wm_editor_t peer;
  wm_editor_open(&peer, &s, 3);
  for (unsigned i = 0; i <= WM_PORT_FIELD; i++)
    memcpy(d->edit.digits[i], peer.digits[i], sizeof peer.digits[i]);
  wm_editor_select(&d->edit, 3);
  d->suggestion = index;
}
static void open_preferences(dashboard_t *d, bool address, bool from_search) {
  wm_editor_t *e = &d->edit;
  d->search_notice = NULL;
  d->waiting_search = false;
  d->suggestions = d->view.near;
  d->suggestion = -1;
  wm_settings_t s = d->view.settings;
  bool empty = !wm_valid_settings(&s);
  if (d->suggestions.count == 1 && !memcmp(s.ip, d->suggestions.peers[0].ip, 4))
    d->suggestions.count = 0;
  if (empty && d->suggestions.local[0]) {
    memcpy(s.ip, d->suggestions.local, 3);
    s.ip[3] = 0;
  }
  wm_editor_open(e, &s, address ? 3 : WM_RATE_FIELD);
  if ((empty || from_search) && d->suggestions.count) {
    int initial = 0;
    for (int i = 0; i < d->suggestions.count; i++)
      if (!memcmp(s.ip, d->suggestions.peers[i].ip, 4))
        initial = i;
    choose_peer(d, initial);
    if (!memcmp(s.ip, d->suggestions.peers[initial].ip, 4))
      snprintf(e->digits[WM_PORT_FIELD], sizeof e->digits[WM_PORT_FIELD], "%u",
               s.port);
  } else if (empty)
    e->digits[3][0] = 0;
  if (!address)
    wm_editor_select(e, WM_RATE_FIELD);
}
static void search_message(dashboard_t *d, const char *text) {
  d->search_notice = text;
  d->search_deadline = d->view.now_ms + 5500;
}
static void search_now(dashboard_t *d) {
  if (d->waiting_search)
    return;
  if (!d->view.wifi)
    search_message(d, "请先连接网络");
  else if (wm_history_recording())
    search_message(d, "请先结束采集");
  else if (d->view.moving)
    search_message(d, "机床运行中，待机后重试");
  else if (!d->source.discover())
    search_message(d, "稍后重试");
  else {
    d->waiting_search = true;
    d->search_notice = NULL;
  }
}
static bool update_search(dashboard_t *d) {
  const wm_metrics_t *v = &d->view;
  if (d->page != LINK || d->web_panel || d->edit.active) {
    d->waiting_search = false;
    d->search_notice = NULL;
    return false;
  }
  if (d->waiting_search && !v->finding) {
    d->waiting_search = false;
    if (!v->wifi)
      search_message(d, "请先连接网络");
    else if (wm_history_recording() || v->moving)
      search_message(d, "机床忙，稍后重试");
    else if (!v->near.count)
      search_message(d, "未找到机床，可手动填写");
    else if (v->near.count > 1 ||
             (v->settings.ip[0] &&
              memcmp(v->settings.ip, v->near.peers[0].ip, 4))) {
      open_preferences(d, true, true);
    } else
      search_message(d, "已找到机床");
    return true;
  }
  if (d->search_notice && (int32_t)(v->now_ms - d->search_deadline) >= 0) {
    d->search_notice = NULL;
    return true;
  }
  return false;
}
#define IS(name) gsp_dash_event_is_##name(event)
static bool edit_action(dashboard_t *d, const esp_gsp_event_t *event) {
  wm_editor_t *e = &d->edit;
  if (!e->active) {
    if (d->page == LINK && IS(findmachine)) {
      search_now(d);
      return true;
    }
    if (d->page != LINK || !(IS(editaddr) || IS(editrate)))
      return false;
    open_preferences(d, IS(editaddr), false);
    return true;
  }
  if (e->saving)
    return true;
  if (IS(cancelprefs)) {
    e->active = false;
  } else if (IS(nextpeer) && d->suggestions.count) {
    choose_peer(d, (d->suggestion + 1) % d->suggestions.count);
  } else if (IS(defaults)) {
    wm_settings_t defaults = wm_defaults();
    if (wm_valid_settings(&d->view.settings))
      memcpy(defaults.ip, d->view.settings.ip, 4);
    wm_editor_open(e, &defaults, 3);
    d->suggestion = -1;
    if (!defaults.ip[0] && d->suggestions.count)
      choose_peer(d, 0);
  } else if (IS(applyprefs)) {
    wm_settings_t s;
    unsigned bad;
    if (!wm_editor_parse(e, &s, &bad)) {
      wm_editor_select(e, bad);
    } else if (!wm_can_switch(&d->view.settings, &s,
                              d->view.moving || wm_history_recording())) {
      e->error = WM_BUSY;
    } else if (d->source.configure(&s)) {
      e->saving = true;
    } else {
      e->error = WM_STORAGE_ERROR;
    }
  } else if (IS(nextfield)) {
    wm_editor_select(e, e->field + 1);
  } else if (IS(erase)) {
    wm_editor_erase(e);
  } else if (IS(fixedrate) || IS(adaptive)) {
    e->fixed = IS(fixedrate);
    e->error = WM_SAVE_IDLE;
  } else {
    const bool fields[] = {IS(edit0), IS(edit1), IS(edit2),
                           IS(edit3), IS(edit4), IS(edit5)};
    const bool digits[] = {IS(digit0), IS(digit1), IS(digit2), IS(digit3),
                           IS(digit4), IS(digit5), IS(digit6), IS(digit7),
                           IS(digit8), IS(digit9)};
    for (unsigned i = 0; i < NELTS(fields); i++)
      if (fields[i])
        wm_editor_select(e, i);
    for (unsigned i = 0; i < NELTS(digits); i++)
      if (digits[i])
        wm_editor_digit(e, i);
  }
  return true;
}
#undef IS
/* Version 3, medium ECC, 29 modules and a four-module quiet zone.
 * The second GSP canvas is available while the Connection tab is selected. */
static void draw_qr(const esp_gsp_canvas_surface_t *s, void *ctx) {
  dashboard_t *d = ctx;
  for (unsigned y = 0; y < s->height; ++y) {
    unsigned v = (s->y + y) / 6 - 4;
    uint32_t row = v < 29 ? atomic_load(&d->qr[v]) : 0;
    for (unsigned x = 0; x < s->width; ++x) {
      unsigned u = (s->x + x) / 6 - 4;
      uint16_t c = u < 29 && (row & (1u << u)) ? 0 : 0xffff;
      put(s, (uint8_t *)s->pixels + y * s->stride_bytes, x,
          atomic_load(&d->qr_ready) ? c : RGB(0x0a1018));
    }
  }
}

static bool encode_qr(dashboard_t *d, wm_access_t service) {
  uint8_t tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(3)], qr[sizeof tmp];
  char data[48];
  snprintf(data, sizeof data, "%s/#%08u", service.url, service.code);
  if (!qrcodegen_encodeText(data, tmp, qr, qrcodegen_Ecc_MEDIUM, 3, 3,
                            qrcodegen_Mask_AUTO, false))
    return false;
  for (int y = 0; y < 29; ++y) {
    unsigned row = 0;
    for (int x = 0; x < 29; ++x)
      if (qrcodegen_getModule(qr, x, y))
        row |= 1u << x;
    atomic_store(&d->qr[y], row);
  }
  return true;
}

static void web_view(dashboard_t *d, enum wm_action action) {
  wm_access_t web = d->source.access(action);
  bool on = web.state == WEB_ON;
  bool enabled = on || web.state == WEB_STARTING || web.state == WEB_NO_WIFI;
  label(d, B(WEBNAME), "%s", on ? "网页已开启" : "网页访问");
  if (!d->web_panel)
    return;
  if (!d->web_changed && d->web.state == web.state && d->web.code == web.code &&
      !strcmp(d->web.url, web.url))
    return;
  d->web_changed = false;
  d->web = web;
  atomic_store(&d->qr_ready, on && encode_qr(d, web));
  check(d, esp_gsp_canvas_invalidate(d->ui, B(QR)));
  label(d, B(WEBURL), "%s",
        on                          ? web.url
        : web.state == WEB_STARTING ? "正在启动"
        : web.state == WEB_NO_WIFI  ? "等待 Wi-Fi 连接"
        : web.state == WEB_ERROR    ? "启动失败"
                                    : "网页访问已关闭");
  if (on)
    label(d, B(WEBCODE), "浏览器访问码    %04u %04u", web.code / 10000,
          web.code % 10000);
  else
    label(d, B(WEBCODE), "%s", enabled ? " " : "请点击下方重新开启");
  label(d, B(WEBTOGGLETEXT), "%s", enabled ? "关闭网页访问" : "开启网页访问");
}

static bool web_action(dashboard_t *d, const esp_gsp_event_t *event) {
  if (!d->web_panel) {
    if (d->page != LINK || d->edit.active || !gsp_dash_event_is_webopen(event))
      return false;
    d->web_panel = d->web_changed = true;
    check(d, esp_gsp_canvas_set_draw_cb(d->ui, B(QR), draw_qr, d));
    show(d, B(WEBPANEL), true);
    web_view(d, ACCESS_ENABLE);
  } else if (gsp_dash_event_is_webback(event)) {
    d->web_panel = false;
    show(d, B(WEBPANEL), false);
    check(d, esp_gsp_canvas_stop(d->ui, B(QR)));
    atomic_store(&d->qr_ready, false);
    d->web = (wm_access_t){0};
  } else if (gsp_dash_event_is_webtoggle(event)) {
    web_view(d, d->web.state == WEB_OFF || d->web.state == WEB_ERROR
                    ? ACCESS_ENABLE
                    : ACCESS_DISABLE);
  }
  return true;
}

static void link_view(dashboard_t *d) {
  const wm_metrics_t *v = &d->view;
  bool finding = d->waiting_search || v->finding;
  label(d, B(FINDLABEL), "%s", finding ? "查找中" : "自动发现");
  tint(d, B(FINDMACHINE_BG),
       finding || !v->wifi || v->moving || wm_history_recording() ? 0x18293c
                                                                  : 0x125349);
  label(d, B(WIFI), "%s",
        v->wifi                                                ? "已连接"
        : v->state == WM_WIFI_FAIL                             ? "启动失败"
        : v->state == WM_UNCONFIGURED || v->state == WM_REPLAY ? "未配置"
                                                               : "正在连接");
  label(d, B(MACHINE), "%s",
        v->state == WM_RX       ? (v->moving ? "运行中" : "待机")
        : v->state == WM_REPLAY ? "回放"
        : v->state == WM_FULL   ? "缓存已满"
        : v->state < 0          ? "初始化失败"
        : v->wifi && v->near.count > 1 && !v->bound ? "发现多台机床"
        : v->wifi && !v->settings.ip[0]             ? "自动查找中"
        : v->wifi                                   ? "离线"
                                                    : "等待网络");
  const wm_settings_t *s = &v->settings;
  if (!s->ip[0])
    label(d, B(ADDRESS), "%s", v->near.count ? "选择机床" : "点击填写");
  else
    label(d, B(ADDRESS), "%u.%u.%u.%u:%u", s->ip[0], s->ip[1], s->ip[2],
          s->ip[3], s->port);
  label(d, B(RATE), "%s  %u Hz", s->fixed ? "固定" : "自适应", s->base);
  label(d, B(LINKHINT), "%s",
        finding                       ? "正在查找机床"
        : d->search_notice            ? d->search_notice
        : v->save == WM_READ_ERROR    ? "配置读取失败，使用默认值"
        : v->save == WM_STORAGE_ERROR ? "设置保存失败"
        : d->saved_until              ? "设置已保存"
        : v->wifi && v->state != WM_RX && v->near.count ? "点击机床地址选择"
        : v->wifi && v->state != WM_RX && v->searches ? "未找到机床，可手动填写"
        : v->bound && v->state == WM_RX ? "已记住机床，自动连接"
                                        : "点击地址或采样率修改设置");
  if (v->state == WM_RX && v->period_ms)
    label(d, B(TARGET), "%u Hz", (1000u + v->period_ms / 2u) / v->period_ms);
  else
    label(d, B(TARGET), "--");
  label(d, B(SAMPLES), "%u 帧", (unsigned)v->samples);
  label(d, B(STORE), "%u%%", (unsigned)v->usage);
}
/* The firmware carries a compact Chinese subset. Unknown titles retain the
 * exact UTF-8 in the job file. Display a stable tool/operation ID as fallback.
 */
static bool caption(char *dst, const char *name) {
  static const char supported[] =
#include "history_chars.inc"
      ;
  int chars = 0, bytes = 0;
  while (*name && chars < 22) {
    unsigned n = (unsigned char)*name < 128 ? 1 : 3;
    if (n == 3 && (unsigned char)*name < 224)
      return false;
    if (n == 3 && (unsigned char)*name >= 240)
      return false;
    if (n == 3 && (!name[1] || !name[2]))
      return false;
    char word[4] = {0};
    memcpy(word, name, n);
    if (!strstr(supported, word))
      return false;
    if (chars + (n == 3 ? 2 : 1) > 22)
      break;
    memcpy(dst + bytes, name, n);
    name += n;
    bytes += n;
    chars += n == 3 ? 2 : 1;
  }
  dst[bytes] = 0;
  return bytes > 0;
}
#include "record_manager.inc"
static void history_menu(dashboard_t *d) {
  static const unsigned rows[] = {B(RECORD0), B(RECORD1), B(RECORD2),
                                  B(RECORD3)};
  static const unsigned left[] = {B(COL0), B(COL1), B(COL2), B(COL3)};
  static const unsigned name[] = {B(ROW0), B(ROW1), B(ROW2), B(ROW3)};
  static const unsigned amount[] = {B(AMT0), B(AMT1), B(AMT2), B(AMT3)};
  const wm_history_t *h = &d->hist;
  char title[64];
  const char *issue = h->disk == H_INDEXING   ? "读取中"
                      : h->disk == H_MISSING  ? "存储未就绪"
                      : h->disk == H_IO       ? "存储故障"
                      : h->disk == H_FULL     ? "存储已满"
                      : h->disk == H_MOUNTING ? "正在准备"
                                              : NULL;
  label(d, B(BACKLABEL), "%s",
        h->stage == H_TOOLS ? "回到实时"
        : h->stage == H_OPS ? "返回刀具"
                            : "返回工序");
  if (h->job)
    label(d, B(JOBNO), "%s %03u", h->example ? "示例" : "任务", h->job);
  else
    label(d, B(JOBNO), "%u MB", h->free_mb);
  if (h->disk == H_INDEXING)
    label(d, B(JOBNAME), "读取中");
  else if (!h->job)
    label(d, B(JOBNAME), "%s", issue ? issue : "暂无加工记录");
  else if (h->stage == H_TOOLS)
    label(d, B(JOBNAME), "%s", caption(title, h->program) ? title : "选择刀具");
  else if (h->stage == H_OPS)
    label(d, B(JOBNAME), "T%u   选择工序", h->tool);
  else
    label(d, B(JOBNAME), "T%u   选择分段", h->tool);
  for (unsigned i = 0; i < 4; i++) {
    unsigned n = h->rows[i].count, id = h->rows[i].number;
    show(d, rows[i], n > 0 && h->disk != H_INDEXING);
    if (!n || h->disk == H_INDEXING) {
      label(d, left[i], "");
      label(d, name[i], "");
      label(d, amount[i], "");
      continue;
    }
    if (h->stage == H_TOOLS) {
      label(d, left[i], "T%u", id);
      label(d, name[i], "%s",
            n == 1 && caption(title, h->rows[i].label) ? title : "查看工序");
      label(d, amount[i], "%u 道工序", n);
    } else if (h->stage == H_OPS) {
      label(d, left[i], "%02u", id);
      label(d, name[i], "%s",
            caption(title, h->rows[i].label) ? title : "工序");
      label(d, amount[i], "%u 点", n);
    } else {
      label(d, left[i], id ? "%02u" : "全部", id);
      if (id)
        label(d, name[i], "第 %u 段原始点", id);
      else
        label(d, name[i], "工序概览");
      label(d, amount[i], "%u 点", n);
    }
  }
  if (issue)
    label(d, B(HISTINFO), "%s", issue);
  else if (!h->pages)
    label(d, B(HISTINFO), "%s",
          h->disk == H_RECORDING ? "记录中" : "暂无刀路点");
  else
    label(d, B(HISTINFO), "%s  %u/%u  余%u MB",
          h->partial   ? "未完成"
          : h->example ? "示例"
                       : "已完成",
          h->page + 1, h->pages, h->free_mb);
}
static void close_history(dashboard_t *d) {
  if (!d->history)
    return;
  d->history = false;
  wm_history_request(H_CLOSE);
  cloud_history(d->cloud, 0, 0, 0);
  cloud_enable(d->cloud, true);
}
static bool history_action(dashboard_t *d, const esp_gsp_event_t *event) {
  if (d->page != MAP)
    return false;
  if (gsp_dash_event_is_badge(event)) {
    if (!d->history) {
      if (wm_history_request(H_OPEN)) {
        d->history = true;
        d->hist = (wm_history_t){.disk = H_INDEXING};
      }
    } else if (d->hist.stage == H_PLOT)
      wm_history_request(H_BACK);
    return true;
  }
  if (!d->history || d->hist.stage == H_PLOT)
    return false;
  if (manager_action(d, event))
    return true;
  if (gsp_dash_event_is_histback(event)) {
    if (d->hist.stage == H_TOOLS)
      close_history(d);
    else
      wm_history_request(H_BACK);
  } else if (gsp_dash_event_is_older(event))
    wm_history_request(H_OLDER);
  else if (gsp_dash_event_is_newer(event))
    wm_history_request(H_NEWER);
  else if (gsp_dash_event_is_pageup(event))
    wm_history_request(H_UP);
  else if (gsp_dash_event_is_pagedown(event))
    wm_history_request(H_DOWN);
  else if (gsp_dash_event_is_pick0(event))
    wm_history_request(H_ROW0);
  else if (gsp_dash_event_is_pick1(event))
    wm_history_request(H_ROW1);
  else if (gsp_dash_event_is_pick2(event))
    wm_history_request(H_ROW2);
  else if (gsp_dash_event_is_pick3(event))
    wm_history_request(H_ROW3);
  else
    return false;
  return true;
}
static void map_view(dashboard_t *d) {
  static const uint16_t bg[] = {B(MAPLOAD_BG), B(MAPFEED_BG), B(MAPRMS_BG),
                                B(MAPFFT_BG)};
  static const uint16_t fg[] = {B(MAPLOAD_FG), B(MAPFEED_FG), B(MAPRMS_FG),
                                B(MAPFFT_FG)};
  cloud_info_t *m = &d->map;
  bool live = d->view.state == WM_RX;
  if (!d->cloud) {
    label(d, B(COORDS), "内存不足");
    headline(d);
    return;
  }
  if (cloud_update(d->cloud, d->view.now_ms, !live && !d->view.samples, m)) {
    check(d, esp_gsp_canvas_invalidate(d->ui, B(CLOUD)));
    label(d, B(READING), "%s", m->reading);
    label(d, B(COORDS), "%s", m->coords);
    label(d, B(LOW), "%s", m->low);
    label(d, B(HIGH), "%s", m->high);
    for (unsigned i = 0; i < 4; i++) {
      tint(d, bg[i], m->metric == i ? 0x16413d : 0x131f2d);
      tint(d, fg[i], m->metric == i ? 0x50e6c0 : 0x99aec2);
    }
  }
  const char *fault = wm_history_fault();
  if (!m->count) {
    headline(d);
    label(d, B(STATUS), "%s",
          fault                    ? fault
          : wm_history_recording() ? "记录中"
                                   : "加工记录");
    return;
  }
  label(d, B(TOOL), "T%d", m->tool);
  if (m->zoom10 == 10)
    label(d, B(LINE), "%u 点", m->count);
  else
    label(d, B(LINE), "%u.%ux", m->zoom10 / 10, m->zoom10 % 10);
  if (d->history) {
    if (m->zoom10 == 10) {
      if (d->hist.part)
        label(d, B(LINE), "第 %u 段", d->hist.part);
      else if (d->hist.shown < d->hist.total)
        label(d, B(LINE), "概览");
    }
    label(d, B(STATUS), "%s", d->hist.example ? "示例回看" : "返回记录");
    tint(d, B(BADGE_BG), 0x384567);
  } else if (fault) {
    label(d, B(STATUS), "%s", fault);
    tint(d, B(BADGE_BG), 0x982f32);
  } else {
    label(d, B(STATUS), "%s",
          m->example               ? "示例/记录"
          : wm_history_recording() ? "记录中"
                                   : "加工记录");
    tint(d, B(BADGE_BG), m->example ? 0x604122 : 0x146356);
  }
}
static void render(dashboard_t *d) {
  d->batch = wm_record_snapshot();
  show(d, B(WEBPANEL), d->web_panel);
  if (d->page == LINK)
    web_view(d, ACCESS_POLL);
  if (d->web_panel)
    return;
  show(d, B(PREFERENCES), d->edit.active);
  if (d->edit.active) {
    edit_view(d);
    return;
  }
  bool menu = d->page == MAP && d->history && d->hist.stage != H_PLOT;
  bool managing = menu && d->hist.stage >= H_JOBS;
  show(d, B(MANAGER), managing && d->hist.stage == H_JOBS);
  show(d, B(REVIEWPANEL), managing && d->hist.stage != H_JOBS);
  show(d, B(RECORDS), menu && !managing);
  show(d, B(MGRENTRY),
       menu && d->hist.stage == H_TOOLS && !wm_history_recording() &&
           d->hist.disk != H_INDEXING);
  if (managing) {
    if (d->hist.stage == H_JOBS)
      manager_menu(d);
    else
      review_menu(d);
    return;
  }
  if (menu)
    history_menu(d);
  else if (d->page == MAP)
    map_view(d);
  else
    headline(d);
  for (unsigned i = 0; i < NELTS(panels); i++) {
    bool on = d->page == i;
    show(d, panels[i], on && !menu);
    tint(d, nav_bg[i], on ? 0x16413d : 0x131f2d);
    tint(d, nav_fg[i], on ? 0x50e6c0 : 0x99aec2);
  }
  if (d->page == LOAD)
    load_view(d);
  if (d->page == AUDIO)
    audio_view(d);
  if (d->page == LINK)
    link_view(d);
}
static void tick(esp_gsp_handle_t ui, void *ctx) {
  dashboard_t *d = ctx;
  d->ticks++;
  bool refresh = d->retry_render;
  d->retry_render = false;
  enum wm_state old = d->view.state;
  bool wifi = d->view.wifi;
  unsigned count = d->view.samples;
  unsigned slot = d->view.now_ms / WM_STEP_MS;
  unsigned searches = d->view.searches;
  d->source.sample(&d->view);
  if (update_search(d)) {
    if (d->edit.active) {
      render(d);
      return;
    }
    refresh = true;
  }
  refresh |= d->page == LINK && searches != d->view.searches;
  wm_recorder_t rec = wm_record_snapshot();
  refresh |= rec.state != d->batch.state ||
             (rec.state == REC_RUNNING && slot != d->view.now_ms / WM_STEP_MS);
  if (d->page == LINK && !d->edit.active)
    web_view(d, ACCESS_POLL);
  if (d->web_panel)
    return;
  if (d->edit.active) {
    if (d->edit.saving && d->view.save != WM_SAVING) {
      d->edit.saving = false;
      if (d->view.save == WM_APPLIED) {
        d->edit.active = false;
        d->saved_until = d->view.now_ms + 2500;
      } else {
        d->edit.error = d->view.save;
      }
      render(d);
    }
    return;
  }
  if (d->saved_until && (int32_t)(d->view.now_ms - d->saved_until) >= 0) {
    d->saved_until = 0;
    if (d->page == LINK)
      render(d);
  }
  if (d->history) {
    wm_history_t h = wm_history_view();
    if (h.serial && h.serial != d->hist.serial) {
      d->hist = h;
      cloud_enable(d->cloud, h.stage == H_PLOT);
      if (h.stage == H_PLOT)
        cloud_history(d->cloud, h.serial, h.shown, h.tool);
    }
  }
  if (d->demo)
    d->demo_ticks =
        (d->demo_ticks + 1) % ((NELTS(replay) - WM_COLUMNS + 1) * 5);
  /* No display work on unchanged idle ticks. Meter has its own 10 Hz cadence.
   */
  if (!refresh && old == d->view.state && wifi == d->view.wifi &&
      count == d->view.samples && d->page != AUDIO && d->page != MAP) {
    if (d->demo && d->demo_ticks % 5)
      return;
    if (!d->demo && (old != WM_RX || slot == d->view.now_ms / WM_STEP_MS))
      return;
  }
  render(d);
}
static void action(esp_gsp_handle_t ui, const esp_gsp_event_t *event,
                   void *ctx) {
  dashboard_t *d = ctx;
  if (web_action(d, event) || edit_action(d, event) ||
      history_action(d, event)) {
    render(d);
    return;
  }
  if (d->page == LOAD && !d->demo && gsp_dash_event_is_badge(event) &&
      (d->view.state == WM_RX || wm_history_recording())) {
    if (d->batch.state == REC_RUNNING)
      wm_record_end(d->view.now_ms);
    else if (d->batch.state != REC_SAVING && d->view.state == WM_RX)
      wm_record_begin(d->view.now_ms);
    render(d);
    return;
  }
  if (d->page == MAP && gsp_dash_event_is_resetview(event))
    cloud_reset(d->cloud);
  else if (d->page == MAP && gsp_dash_event_is_mapload(event))
    cloud_choose(d->cloud, SPINDLE);
  else if (d->page == MAP && gsp_dash_event_is_mapfeed(event))
    cloud_choose(d->cloud, FEED);
  else if (d->page == MAP && gsp_dash_event_is_maprms(event))
    cloud_choose(d->cloud, LEVEL);
  else if (d->page == MAP && gsp_dash_event_is_mapfft(event))
    cloud_choose(d->cloud, PEAK);
  else if (gsp_dash_event_is_demo(event) && d->view.state != WM_RX) {
    d->demo = true;
    d->demo_ticks = 0;
  } else if (gsp_dash_event_is_badge(event) && d->demo) {
    d->demo = false;
  } else if (gsp_dash_event_is_mic(event) || gsp_dash_event_is_pause(event)) {
    if (d->page != AUDIO || d->view.audio.testing || wm_history_recording() ||
        (d->view.audio.listening && !d->view.audio.preview))
      return;
    if (gsp_dash_event_is_mic(event)) {
      if (!d->source.meter_test())
        return;
      d->preview = false;
    } else
      d->preview = !d->preview;
    d->source.preview(d->preview);
  } else {
    enum page old = d->page;
    if (gsp_dash_event_is_load(event) ||
        (gsp_dash_event_is_badge(event) && wm_history_recording()))
      d->page = LOAD;
    else if (gsp_dash_event_is_audio(event))
      d->page = AUDIO;
    else if (gsp_dash_event_is_map(event))
      d->page = MAP;
    else if (gsp_dash_event_is_link(event) || gsp_dash_event_is_badge(event))
      d->page = LINK;
    else
      return;
    if (old == MAP)
      close_history(d);
    if (old != d->page) {
      /* GSP simulator and stock BSP support two concurrent canvas slots.
       * Keep the load chart and bind the second surface only when visible. */
      if (old == AUDIO)
        check(d, esp_gsp_canvas_stop(ui, B(METER)));
      if (old == MAP)
        check(d, esp_gsp_canvas_stop(ui, B(CLOUD)));
      if (d->page == AUDIO)
        check(d, esp_gsp_canvas_set_draw_cb(ui, B(METER), draw_meter, d));
      if (d->page == MAP)
        check(d,
              esp_gsp_canvas_set_draw_cb(ui, B(CLOUD), cloud_draw, d->cloud));
      cloud_enable(d->cloud, d->page == MAP);
    }
    if (old != d->page && (old == AUDIO || d->page == AUDIO)) {
      d->preview = d->page == AUDIO && !d->view.audio.testing;
      d->source.preview(d->preview);
    }
    if (d->page != LOAD)
      d->demo = false;
  }
  render(d);
}
esp_gsp_err_t dashboard_create(esp_gsp_handle_t ui, dashboard_source_t source,
                               dashboard_t **out) {
  if (!ui || !out || !source.sample || !source.meter_test || !source.preview ||
      !source.spectrum || !source.configure || !source.discover)
    return ESP_GSP_ERR_INVALID_ARG;
  *out = NULL;
  dashboard_t *d = calloc(1, sizeof *d);
  if (!d)
    return ESP_GSP_ERR_NO_MEM;
  d->ui = ui;
  d->source = source;
  waterfall_palette(d);
  *out = d;
  source.sample(&d->view);
  check(d, esp_gsp_canvas_set_draw_cb(ui, B(HEAT), draw_heat, d));
  d->cloud = cloud_create();
  if (d->cloud)
    check(d, esp_gsp_set_pointer_observer(ui, cloud_touch, d->cloud));
#ifdef ESP_PLATFORM
  /* The simulator bridge exposes a single pointer. Two contacts come from
   * the GSP LCD adapter on the Mosaico. */
  if (d->cloud)
    check(d, esp_gsp_on_pinch(ui, cloud_pinch, d->cloud));
#endif
  /* A queued paint or optional gesture failure must not disable touch or
   * the dashboard clock. Dispatch the initial paint from the GSP task. */
  d->retry_render = true;
  esp_gsp_err_t handlers = esp_gsp_on_event(ui, action, d);
  if (handlers != ESP_GSP_OK)
    return handlers;
  d->timer = esp_gsp_timer_create(ui, TICK_MS, tick, d);
  if (!d->timer)
    return ESP_GSP_ERR_NO_MEM;
  return ESP_GSP_OK;
}

int dashboard_health(dashboard_t *d, unsigned *ticks) {
  *ticks = d ? atomic_load(&d->ticks) : 0;
  return d ? atomic_load(&d->error) : ESP_GSP_ERR_NO_MEM;
}
void dashboard_destroy(dashboard_t *d) {
  if (!d)
    return;
  esp_gsp_on_event(d->ui, NULL, NULL);
  if (d->timer)
    esp_gsp_timer_delete(d->ui, d->timer);
  if (d->web_panel)
    esp_gsp_canvas_stop(d->ui, B(QR));
  esp_gsp_canvas_stop(d->ui, B(HEAT));
  if (d->page == AUDIO)
    esp_gsp_canvas_stop(d->ui, B(METER));
  esp_gsp_set_pointer_observer(d->ui, NULL, NULL);
#ifdef ESP_PLATFORM
  esp_gsp_on_pinch(d->ui, NULL, NULL);
#endif
  if (d->page == MAP)
    esp_gsp_canvas_stop(d->ui, B(CLOUD));
  cloud_destroy(d->cloud);
  free(d);
}
bool dashboard_pointer(dashboard_t *d, int x, int y, bool pressed) {
  return d && cloud_pointer(d->cloud, x, y, pressed);
}
