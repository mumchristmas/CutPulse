#include "toolmap.h"
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
#define ENTER() portENTER_CRITICAL(&mux)
#define EXIT() portEXIT_CRITICAL(&mux)
#define ALLOC(n) heap_caps_calloc(1, (n), MALLOC_CAP_SPIRAM)
#else
/* Single-threaded host adapter. */
#define ENTER() ((void)0)
#define EXIT() ((void)0)
#define ALLOC(n) calloc(1, (n))
#endif

enum { SEGMENTS = 32, RECENT = 6 };
typedef struct {
  wm_dot_t dots[WM_MAP_CAP];
  uint8_t bands[WM_MAP_CAP][WM_BANDS], skew[WM_MAP_CAP];
  uint32_t times[WM_MAP_CAP];
} points_t;
static struct {
  points_t *p;
  wm_span_t spans[SEGMENTS];
  uint32_t oldest, current, frame_id, next, generation, reset_at;
  wm_spectrum_t recent[RECENT];
  unsigned audio;
} m;

bool wm_map_init(void) {
  if (!m.p)
    m.p = ALLOC(sizeof(points_t));
  m.oldest = m.next = 1;
  return m.p != NULL;
}
void wm_map_free(void) {
  free(m.p);
  memset(&m, 0, sizeof m);
}

void wm_map_detach(void) {
  ENTER();
  m.oldest = m.current + 1;
  m.reset_at = m.next;
  m.audio = 0;
  EXIT();
}
static uint32_t first_id(void) {
  uint32_t oldest = m.next > WM_MAP_CAP ? m.next - WM_MAP_CAP : 1;
  return oldest > m.reset_at ? oldest : m.reset_at;
}
static void match(unsigned i, const wm_spectrum_t *f) {
  int64_t dt = (int64_t)f->center_ms - m.p->times[i];
  if (dt < 0)
    dt = -dt;
  if (dt > WM_MAP_SKEW || dt >= m.p->skew[i])
    return;
  m.p->skew[i] = dt;
  m.p->dots[i].hz = f->hz;
  m.p->dots[i].rms10 = f->rms10;
  memcpy(m.p->bands[i], f->bands, WM_BANDS);
  m.generation++;
}
void wm_map_fft(const wm_spectrum_t *f) {
  if (!m.p)
    return;
  ENTER();
  m.recent[m.audio++ % RECENT] = *f;
  /* The FFT window center precedes publication. Only revisit the tail. */
  for (uint32_t id = m.next; id > first_id() && m.next - id < RECENT;) {
    unsigned i = (--id) % WM_MAP_CAP;
    if ((int64_t)f->center_ms - m.p->times[i] > WM_MAP_SKEW)
      break;
    match(i, f);
  }
  EXIT();
}
static void append_point(uint32_t ms, uint32_t frame_id, int tool,
                         const int32_t *xyz, int feed, int16_t s10, bool timed,
                         bool machine) {
  if (!m.p || tool < 0 || tool > UINT16_MAX || feed < 0 || feed > UINT16_MAX ||
      (!machine && (!tool || !feed)))
    return;
  ENTER();
  wm_span_t *s = &m.spans[m.current % SEGMENTS];
  if (m.current < m.oldest || m.frame_id != frame_id || s->tool != tool ||
      s->machine != machine) {
    m.current++;
    m.frame_id = frame_id;
    s = &m.spans[m.current % SEGMENTS];
    *s = (wm_span_t){
        .first = m.next, .serial = m.current, .tool = tool, .machine = machine};
    if (m.current - m.oldest >= SEGMENTS)
      m.oldest++;
  }
  unsigned i = m.next++ % WM_MAP_CAP;
  s->end = m.next;
  m.generation++;
  while (m.oldest < m.current && m.spans[m.oldest % SEGMENTS].end <= first_id())
    m.oldest++;
  m.p->dots[i] = (wm_dot_t){.xyz = {xyz[0], xyz[1], xyz[2]},
                            .feed = feed,
                            .s10 = s10,
                            .rms10 = WM_MAP_MUTE};
  m.p->times[i] = ms;
  /* Zero forbids any match on slow round trips. */
  m.p->skew[i] = timed ? WM_MAP_SKEW + 1 : 0;
  for (unsigned j = 0; j < RECENT && j < m.audio; j++)
    match(i, &m.recent[j]);
  EXIT();
}
void wm_map_add(uint32_t ms, uint32_t frame_id, int tool, const int32_t *xyz,
                int feed, int16_t s10, bool timed) {
  append_point(ms, frame_id, tool, xyz, feed, s10, timed, false);
}
void wm_map_machine(uint32_t ms, uint32_t frame_id, int tool, const int32_t *xyz,
                    int feed, int16_t s10, bool timed) {
  append_point(ms, frame_id, tool, xyz, feed, s10, timed, true);
}
wm_span_t wm_map_span(uint32_t serial) {
  if (!m.p)
    return (wm_span_t){.tool = -1};
  ENTER();
  if (serial < m.oldest || serial > m.current)
    serial = m.current;
  wm_span_t s = m.current < m.oldest ? (wm_span_t){0}
                                      : m.spans[serial % SEGMENTS];
  if (s.serial) {
    s.segments = m.current - m.oldest + 1;
    if (s.first < first_id())
      s.first = first_id();
    s.generation = m.generation;
  }
  EXIT();
  return s;
}
bool wm_map_copy(uint32_t first, size_t n, wm_dot_t *dst) {
  if (!m.p || n > WM_MAP_CAP)
    return false;
  while (n) {
    size_t i = first % WM_MAP_CAP, len = WM_MAP_CAP - i;
    if (len > 32)
      len = 32;
    if (len > n)
      len = n;
    ENTER();
    bool ok = first >= first_id() && first < m.next && len <= m.next - first;
    if (ok)
      memcpy(dst, m.p->dots + i, len * sizeof(*dst));
    EXIT();
    if (!ok)
      return false;
    n -= len;
    dst += len;
    first += len;
  }
  return true;
}
bool wm_map_bands(uint32_t id, uint8_t out[WM_BANDS]) {
  if (!m.p)
    return false;
  ENTER();
  unsigned i = id % WM_MAP_CAP;
  bool ok =
      id >= first_id() && id < m.next && m.p->dots[i].rms10 != WM_MAP_MUTE;
  if (ok)
    memcpy(out, m.p->bands[i], WM_BANDS);
  EXIT();
  return ok;
}
