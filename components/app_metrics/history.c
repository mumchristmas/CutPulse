#include "history.h"
#include "archive.h"
#include <dirent.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mosaico_nand_storage.h"
static portMUX_TYPE hist_mux = portMUX_INITIALIZER_UNLOCKED;
#define ENTER() portENTER_CRITICAL(&hist_mux)
#define EXIT() portEXIT_CRITICAL(&hist_mux)
#define ALLOC(n, s) heap_caps_calloc(n, s, MALLOC_CAP_SPIRAM)
#else
#define ENTER() ((void)0)
#define EXIT() ((void)0)
#define ALLOC(n, s) calloc(n, s)
#endif

/* Append-only WMJ1. One file contains self-describing samples, section
 * markers and a compact seek index at the end. A torn tail can be ignored
 * without ever reopening a recording for write. */
enum {
  HEAD = 0x314a4d57,
  SECTION,
  FRAME,
  INDEX,
  END,
  PLOT = 1,
  GAP = 2,
  FINISH = 4,
  MACHINE = 8,
  /* HEAD capability bit. New empty jobs must not use legacy inference. */
  CLASSIFIED = 1,
  /* Cover a 30-second shared-volume trim even at 20 Hz. */
  QUEUE = 1024,
  PAGE = 4096,
  RESERVE = 4 * 1024 * 1024,
  CHUNK = 128
};
typedef struct {
  uint32_t first, end, count, frame, tool, op_line, line;
  char title[64];
  /* Previously zero-filled SECTION / INDEX tail. Existing WMJ1 files read
   * as run 0. Keep the first 96 bytes and all sample offsets unchanged. */
  uint32_t run;
  char program[64];
} section_t;
_Static_assert(offsetof(section_t, run) == 92 &&
                   offsetof(section_t, program) == 96,
               "WMJ1 section offsets");
typedef struct {
  wm_dot_t dot;
  uint8_t bands[WM_BANDS];
} point_t;
typedef struct {
  uint32_t tag;
  union {
    struct {
      uint32_t id, start, example;
      char name[64];
      uint8_t features;
    } head;
    section_t sec;
    struct {
      point_t point;
      uint32_t ms, line, rpm;
      int32_t mcs[6], rotary[3];
      int16_t xyza[4], reserved, c, temp;
      uint16_t tool, rtt;
      uint8_t status, flags;
    } sample;
    struct {
      uint32_t sections, samples, points, lost, last_ms, partial;
    } end;
  };
  uint32_t crc;
} record_t;
_Static_assert(offsetof(record_t, sample.reserved) == 176 &&
                   offsetof(record_t, sample.c) == 178,
               "WMJ1 C load offset");
_Static_assert(sizeof(record_t) == 192, "WMJ1 record layout");
_Static_assert(offsetof(record_t, head.features) == 80, "WMJ1 header features");

typedef struct {
  wm_observation_t v;
  uint8_t skew;
  int16_t rms10;
  uint16_t hz;
  uint8_t bands[WM_BANDS];
} pending_t;
typedef struct {
  section_t *sec;
  unsigned count, cap, id;
  record_t header;
  bool partial, inferred;
} index_t;
typedef struct {
  FILE *fp;
  index_t index;
  uint32_t next, frames, points, ms, run;
  bool boundary, last_finish;
} writer_t;
static struct {
  char dir[120];
  uint64_t free;
  unsigned newest, highwater;
  FILE *exporting;
  pending_t *queue;
  uint32_t in, out;
  atomic_uint lost, written, committed, space;
  wm_spectrum_t recent[6];
  unsigned audio;
  writer_t w;
  atomic_int disk, command;
  unsigned command_serial;
  atomic_bool maintaining;
  atomic_bool active; /* physical writer handle, disk task only */
  wm_recorder_t rec;  /* published under hist_mux, including the input gate */
  wm_history_t ui, shown;
  index_t read;
  unsigned row_id[4], section, tool_page, op_page;
  /* Transient seek table for the selected operation only. Extra-long
   * operations beyond the table fall back to counting valid records. */
  uint32_t page_start[256];
  point_t *view;
  atomic_uint volume_kib, free_kib;
} a;

static uint32_t checksum(const record_t *r) {
  uint32_t crc = UINT32_MAX;
  const uint8_t *b = (const uint8_t *)r;
  for (unsigned i = 0; i < sizeof(*r) - 4; i++) {
    crc ^= b[i];
    for (unsigned j = 0; j < 8; j++)
      crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
  }
  return ~crc;
}
static void path_for(char *file, unsigned id) {
  snprintf(file, 150, "%s/%08u.wmj", a.dir, id);
}
static bool valid(const record_t *r) { return checksum(r) == r->crc; }
static bool get(FILE *f, record_t *r) {
  return fread(r, 1, sizeof(*r), f) == sizeof(*r) && valid(r);
}
static bool seek_row(FILE *f, uint32_t i) {
  return i <= INT32_MAX / sizeof(record_t) &&
         !fseek(f, (long)(i * sizeof(record_t)), SEEK_SET);
}
static bool sync_file(FILE *f) { return !fflush(f) && !fsync(fileno(f)); }
static bool add(index_t *idx, const section_t *s) {
  if (idx->count == idx->cap) {
    unsigned size = idx->cap ? idx->cap * 2 : 16;
    if (size > 8192)
      return false;
    section_t *p = ALLOC(size, sizeof(*p));
    if (!p)
      return false;
    if (idx->count)
      memcpy(p, idx->sec, idx->count * sizeof(*p));
    free(idx->sec);
    idx->sec = p;
    idx->cap = size;
  }
  idx->sec[idx->count++] = *s;
  return true;
}
static void clear(index_t *idx) {
  free(idx->sec);
  memset(idx, 0, sizeof *idx);
}
static void space(void) {
#ifdef ESP_PLATFORM
  uint64_t total = 0, used = 0;
  if (mosaico_nand_storage_info(&total, &used, NULL, NULL) == ESP_OK &&
      used <= total) {
    a.free = total - used;
    a.volume_kib = total >> 10;
  } else
    a.free = 0;
#endif
  a.space = a.free >> 20;
  a.free_kib = a.free >> 10;
}
bool wm_history_maintaining(void) { return a.maintaining; }
static void maintenance(void) {
  a.maintaining = true;
#ifdef ESP_PLATFORM
  if (mosaico_nand_storage_reclaim() != ESP_OK)
    a.disk = H_IO;
#endif
  space();
  a.maintaining = false;
}
#ifdef ESP_PLATFORM
static SemaphoreHandle_t disk_mutex;
static bool try_lock(void) {
  return disk_mutex && xSemaphoreTake(disk_mutex, pdMS_TO_TICKS(500)) == pdTRUE;
}
static void lock_disk(void) { xSemaphoreTake(disk_mutex, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(disk_mutex); }
#else
static bool try_lock(void) { return true; }
static void lock_disk(void) {}
static void unlock(void) {}
#endif
static void cancel_export(void) {
  if (a.exporting)
    fclose(a.exporting);
  a.exporting = NULL;
}
static unsigned file_id(const char *name) {
  if (strlen(name) != 12 || strcmp(name + 8, ".wmj") ||
      strspn(name, "0123456789") != 8)
    return 0;
  return (unsigned)strtoul(name, NULL, 10);
}
static unsigned find_job(unsigned before, unsigned after) {
  DIR *dir = opendir(a.dir);
  if (!dir)
    return 0;
  unsigned found = 0;
  struct dirent *e;
  while ((e = readdir(dir))) {
    unsigned n = file_id(e->d_name);
    if (!n)
      continue;
    if (after && n > after && (!found || n < found))
      found = n;
    if (!after && n < before && n > found)
      found = n;
  }
  closedir(dir);
  return found;
}
static bool mount_dir(const char *dir, uint64_t bytes) {
  if (strlen(dir) >= sizeof a.dir)
    return false;
  strcpy(a.dir, dir);
  if (mkdir(dir, 0755) && errno != EEXIST)
    return false;
  DIR *d = opendir(dir);
  if (!d)
    return false;
  closedir(d);
  a.free = bytes;
  space();
  a.highwater = a.newest = find_job(UINT32_MAX, 0);
  a.disk = a.free > RESERVE ? H_OK : H_FULL;
  return true;
}
static bool put(record_t *r) {
  if (a.free < RESERVE + sizeof *r) {
    a.disk = H_FULL;
    return false;
  }
  r->crc = checksum(r);
  if (fwrite(r, 1, sizeof *r, a.w.fp) != sizeof *r) {
    a.disk = errno == ENOSPC ? H_FULL : H_IO;
    return false;
  }
  a.w.next++;
  a.free -= sizeof *r;
  a.space = a.free >> 20;
  a.free_kib = a.free >> 10;
  return true;
}
wm_recorder_t wm_record_snapshot(void) {
  ENTER();
  wm_recorder_t r = a.rec;
  EXIT();
  return r;
}

bool wm_history_recording(void) {
  enum wm_rec_state state = wm_record_snapshot().state;
  return state == REC_RUNNING || state == REC_SAVING;
}

bool wm_record_begin(uint32_t now) {
  ENTER();
  bool ok = a.queue && a.disk == H_OK && a.rec.state != REC_RUNNING &&
            a.rec.state != REC_SAVING && a.in == a.out;
  if (ok) {
    a.rec = (wm_recorder_t){
        .state = REC_RUNNING, .serial = a.rec.serial + 1, .start_ms = now};
    a.audio = 0;
  }
  EXIT();
  return ok;
}
bool wm_record_end(uint32_t now) {
  ENTER();
  bool ok = a.rec.state == REC_RUNNING;
  if (ok) {
    a.rec.stop_ms = now;
    a.rec.state = REC_SAVING;
  }
  EXIT();
  return ok;
}

static void fail(void) {
  if (a.disk != H_FULL)
    a.disk = H_IO;
  if (a.w.fp)
    fclose(a.w.fp);
  clear(&a.w.index);
  a.w = (writer_t){0};
  a.active = false;
  ENTER();
  a.out = a.in;
  a.rec.state = REC_FAILED;
  EXIT();
  maintenance();
}
static bool begin(const pending_t *t) {
  cancel_export();
  if (a.highwater >= 99999999)
    return false;
  writer_t *w = &a.w;
  unsigned id = a.highwater + 1;
  char path[150];
  path_for(path, id);
  /* Never reuse an existing path, including an incomplete previous job. */
  struct stat st;
  if (!stat(path, &st) || errno != ENOENT)
    return false;
  w->fp = fopen(path, "wbx");
  if (!w->fp)
    return false;
  setvbuf(w->fp, NULL, _IOFBF, 8192);
  a.highwater = a.newest = id;
  a.active = true;
  a.disk = H_RECORDING;
  w->index.id = id;
  ENTER();
  a.rec.job = id;
  uint32_t started = a.rec.start_ms;
  EXIT();
  record_t r = {.tag = HEAD,
                .head = {.id = id, .start = started, .features = CLASSIFIED}};
  memcpy(r.head.name, t->v.program, sizeof r.head.name);
  if (!r.head.name[0])
    snprintf(r.head.name, sizeof r.head.name, "WM-%08u", id);
  w->index.header = r;
  return put(&r) && sync_file(w->fp);
}
static void finish(void) {
  writer_t *w = &a.w;
  if (!w->fp)
    return;
  for (unsigned i = 0; i < w->index.count; i++) {
    record_t r = {.tag = INDEX, .sec = w->index.sec[i]};
    if (!put(&r)) {
      fail();
      return;
    }
  }
  wm_recorder_t rec = wm_record_snapshot();
  record_t r = {.tag = END,
                .end = {w->index.count, w->frames, w->points, rec.lost, w->ms,
                        rec.lost != 0}};
  bool ok = put(&r) && sync_file(w->fp);
  if (fclose(w->fp))
    ok = false;
  w->fp = NULL;
  if (!ok) {
    fail();
    return;
  }
  a.committed = w->index.id;
  clear(&w->index);
  *w = (writer_t){0};
  a.active = false;
  /* The footer is synced and fclose has succeeded. Do not make the next
   * manual start wait for the BSP's synchronous traversal. During TRIM
   * only the bounded producer queue can accept new observations. */
  a.maintaining = true;
  a.disk = a.free <= RESERVE ? H_FULL : H_OK;
  ENTER();
  a.rec.state = REC_SAVED;
  EXIT();
  maintenance();
  if (a.disk == H_OK && a.free <= RESERVE)
    a.disk = H_FULL;
}
static bool append(const pending_t *t) {
  const wm_observation_t *v = &t->v;
  writer_t *w = &a.w;
  index_t *idx = &w->index;
  /* An explicit finish separates repeated operations within ONE file.
   * Repeated idle/finished packets do not manufacture empty runs. */
  unsigned tool = v->tool > 0 ? (unsigned)v->tool : 0;
  bool plot = v->plot && v->feed >= 0 && v->feed <= UINT16_MAX &&
              tool <= UINT16_MAX && (v->machine || (tool && v->feed));
  if (plot) {
    section_t *prev = idx->count ? idx->sec + idx->count - 1 : NULL;
    bool changed = prev && v->program[0] &&
                   strncmp(prev->program, v->program, sizeof prev->program);
    if (!prev || changed || w->boundary) {
      w->run++;
      w->boundary = false;
    }
    if (!prev || prev->run != w->run || prev->tool != tool ||
        prev->frame != v->frame || prev->op_line != v->op_line) {
      record_t r = {.tag = SECTION,
                    .sec = {.first = w->next + 1,
                            .frame = v->frame,
                            .tool = tool,
                            .op_line = v->op_line,
                            .line = v->line,
                            .run = w->run}};
      memcpy(r.sec.program, v->program, sizeof r.sec.program);
      memcpy(r.sec.title, v->operation, sizeof r.sec.title);
      if (!add(idx, &r.sec) || !put(&r))
        return false;
    }
    idx->sec[idx->count - 1].end = w->next + 1;
    idx->sec[idx->count - 1].count++;
    w->points++;
  }
  record_t r = {.tag = FRAME};
  wm_dot_t *p = &r.sample.point.dot;
  memcpy(p->xyz, v->pos + 6, sizeof p->xyz);
  p->feed = v->feed > 0 && v->feed <= UINT16_MAX ? v->feed : 0;
  p->s10 = v->load[0];
  p->rms10 = t->rms10;
  p->hz = t->hz;
  memcpy(r.sample.point.bands, t->bands, WM_BANDS);
  r.sample.ms = v->ms;
  r.sample.line = v->line;
  r.sample.rpm = v->rpm;
  r.sample.tool = tool <= UINT16_MAX ? tool : 0;
  r.sample.rtt = v->rtt > 65535 ? 65535 : v->rtt;
  r.sample.temp = v->temp;
  r.sample.status = v->state;
  /* WMJ1 keeps its 192-byte layout. Offset 176 is reserved and zero. */
  memcpy(r.sample.xyza, v->load + 1, sizeof r.sample.xyza);
  r.sample.c = v->load[WM_C_CHANNEL];
  memcpy(r.sample.mcs, v->pos, sizeof r.sample.mcs);
  memcpy(r.sample.rotary, v->pos + 9, sizeof r.sample.rotary);
  r.sample.flags = (plot ? PLOT : 0) | (v->gap ? GAP : 0) |
                   (v->finished ? FINISH : 0) |
                   (plot && v->machine ? MACHINE : 0);
  if (!put(&r))
    return false;
  w->ms = v->ms;
  if (v->finished && !w->last_finish && !v->machine)
    w->boundary = true;
  w->last_finish = v->finished;
  w->frames++;
  a.written++;
  return w->frames % CHUNK || sync_file(w->fp);
}

/* A frame becomes immutable after 350 ms, leaving time for both adjacent
 * overlapping FFT windows. Delayed filesystems cannot block either producer. */
static void attach(pending_t *t, const wm_spectrum_t *f) {
  int64_t dt = (int64_t)t->v.ms - f->center_ms;
  if (dt < 0)
    dt = -dt;
  if (dt >= t->skew || dt > WM_MAP_SKEW)
    return;
  t->skew = dt;
  t->rms10 = f->rms10;
  t->hz = f->hz;
  memcpy(t->bands, f->bands, sizeof t->bands);
}
void wm_history_audio(const wm_spectrum_t *f) {
  if (!a.queue)
    return;
  ENTER();
  if ((a.rec.state != REC_RUNNING && a.rec.state != REC_SAVING) ||
      f->center_ms < a.rec.start_ms ||
      (a.rec.state == REC_SAVING && f->center_ms > a.rec.stop_ms)) {
    EXIT();
    return;
  }
  a.recent[a.audio++ % 6] = *f;
  uint32_t n = a.in - a.out;
  for (unsigned i = 0; i < n && i < 6; i++)
    attach(&a.queue[(a.in - 1 - i) % QUEUE], f);
  EXIT();
}
bool wm_history_enqueue(const wm_observation_t *v) {
  if (!a.queue)
    return false;
  ENTER();
  if (a.rec.state != REC_RUNNING || v->ms < a.rec.start_ms) {
    EXIT();
    return false;
  }
  if (a.in - a.out >= QUEUE) {
    a.rec.lost++;
    a.lost++;
    EXIT();
    return false;
  }
  a.rec.frames++;
  pending_t *t = &a.queue[a.in++ % QUEUE];
  *t = (pending_t){.v = *v,
                   .rms10 = WM_MAP_MUTE,
                   .skew = v->rtt <= 150 ? WM_MAP_SKEW + 1 : 0};
  for (unsigned i = 0; i < a.audio && i < 6; i++)
    attach(t, &a.recent[i]);
  EXIT();
  return true;
}
static void take(uint32_t now) {
  for (int i = 0; i < QUEUE; i++) {
    pending_t t;
    ENTER();
    if (a.in == a.out || (int32_t)(now - a.queue[a.out % QUEUE].v.ms) < 350) {
      EXIT();
      break;
    }
    t = a.queue[a.out++ % QUEUE];
    EXIT();
    if ((!a.w.fp && (a.disk != H_OK || !begin(&t))) || !append(&t)) {
      fail();
      break;
    }
  }
  /* The producer gate and the queue boundary share one critical section.
   * Stop needs no new reply and also works while Wi-Fi is down. */
  ENTER();
  bool drained = a.rec.state == REC_SAVING && a.in == a.out;
  if (drained && !a.w.fp)
    a.rec.state = REC_EMPTY;
  EXIT();
  if (drained && a.w.fp)
    finish();
}
const char *wm_history_fault(void) {
  switch (a.disk) {
  case H_MISSING:
    return "存储未就绪";
  case H_IO:
    return "存储故障";
  case H_FULL:
    return "存储已满";
  default:
    return NULL;
  }
}
/* A sectionless legacy file has neither NC blocks nor a handwheel signal.
 * Only infer the two observed WM-100 motion patterns from verified frames. */
typedef struct {
  int32_t pos[6];
  uint16_t tool;
  bool idle;
} previous_t;
static bool legacy_motion(previous_t *prev, const record_t *r) {
  bool idle = !r->sample.status && !r->sample.line;
  bool moved = idle && prev->idle && r->sample.tool == prev->tool &&
               !(r->sample.flags & GAP) &&
               wm_axes_changed(prev->pos, r->sample.mcs);
  prev->idle = idle;
  prev->tool = r->sample.tool;
  memcpy(prev->pos, r->sample.mcs, sizeof prev->pos);
  return moved || (r->sample.status == 1 && r->sample.tool == 33 &&
                   !r->sample.line && !r->sample.rpm &&
                   r->sample.point.dot.feed > 0);
}
static bool infer_sections(FILE *f, index_t *idx, unsigned rows) {
  if (!seek_row(f, 1))
    return false;
  previous_t prev = {0};
  section_t *active = NULL;
  record_t r;
  for (unsigned i = 1; i < rows; ++i) {
    if (!get(f, &r)) {
      idx->partial = true;
      break;
    }
    if (r.tag == END)
      break;
    if (r.tag != FRAME || (r.sample.flags & PLOT))
      return false;
    if (active && active->tool != r.sample.tool)
      active = NULL;
    if (!legacy_motion(&prev, &r))
      continue;
    if (!active) {
      /* Reuse the record after consuming its sample to keep stack use low. */
      r.sec = (section_t){.first = i, .tool = prev.tool, .title = "MCS (推断)"};
      if (!add(idx, &r.sec))
        return false;
      active = &idx->sec[idx->count - 1];
    }
    active->end = i + 1;
    active->count++;
  }
  idx->inferred = idx->count != 0;
  return true;
}
static bool load_index(unsigned id) {
  if (!id || (a.active && id == a.w.index.id))
    return false;
  char file[150];
  path_for(file, id);
  FILE *f = fopen(file, "rb");
  if (!f)
    return false;
  index_t *idx = &a.read;
  clear(idx);
  bool ok = false;
  if (!get(f, &idx->header) || idx->header.tag != HEAD ||
      idx->header.head.id != id)
    goto done;
  idx->header.head.name[63] = 0;
  if (fseek(f, 0, SEEK_END))
    goto done;
  long bytes = ftell(f);
  if (bytes < (long)sizeof(record_t))
    goto done;
  uint32_t rows = bytes / sizeof(record_t);
  record_t r;
  bool legacy = !(idx->header.head.features & CLASSIFIED);
  if (!(bytes % sizeof(record_t)) && seek_row(f, rows - 1) && get(f, &r) &&
      r.tag == END && rows >= 2 && r.end.sections <= rows - 2) {
    unsigned n = r.end.sections;
    legacy = legacy && !n && !r.end.points && r.end.samples == rows - 2;
    idx->partial = r.end.partial || r.end.lost;
    if (!seek_row(f, rows - 1 - n))
      goto done;
    for (unsigned i = 0; i < n; i++) {
      if (!get(f, &r) || r.tag != INDEX || r.sec.end > rows - 1 - n ||
          r.sec.first >= r.sec.end || !r.sec.count ||
          r.sec.count > r.sec.end - r.sec.first || !add(idx, &r.sec))
        goto done;
    }
  } else {
    /* Incomplete jobs stay read-only. Reconstruct only the verified prefix. */
    idx->partial = true;
    if (!seek_row(f, 1))
      goto done;
    while (get(f, &r)) {
      if (r.tag == SECTION) {
        legacy = false;
        if (!add(idx, &r.sec))
          goto done;
      } else if (r.tag == FRAME) {
        if (idx->count && (r.sample.flags & PLOT)) {
          section_t *s = &idx->sec[idx->count - 1];
          s->count++;
          s->end = (uint32_t)ftell(f) / sizeof(record_t);
        }
      } else
        break;
    }
    if (idx->count && !idx->sec[idx->count - 1].count)
      idx->count--;
  }
  if (legacy && !idx->count && !infer_sections(f, idx, rows))
    goto done;
  for (unsigned i = 0; i < idx->count; i++)
    idx->sec[i].title[63] = 0;
  idx->id = id;
  ok = true;
done:
  fclose(f);
  if (!ok)
    clear(idx);
  return ok;
}
static void publish(void) {
  a.ui.free_mb = a.space;
  a.ui.serial++;
  ENTER();
  a.shown = a.ui;
  EXIT();
}
wm_history_t wm_history_view(void) {
  ENTER();
  wm_history_t r = a.shown;
  EXIT();
  return r;
}
/* Always retain a measured sample and its own spectrum. In the overview
 * choose the largest S in each time bucket. Detail pages never decimate. */
static bool load_page(unsigned part) {
  index_t *idx = &a.read;
  if (a.section >= idx->count)
    return false;
  section_t *s = &idx->sec[a.section];
  if (part > (s->count + PAGE - 1) / PAGE)
    return false;
  if (!a.view)
    a.view = ALLOC(PAGE, sizeof(point_t));
  if (!a.view)
    return false;
  char file[150];
  path_for(file, idx->id);
  FILE *f = fopen(file, "rb");
  if (!f)
    return false;
  unsigned begin = part ? (part - 1) * PAGE : 0,
           stop = part && s->count - begin > PAGE ? begin + PAGE : s->count;
  unsigned n = 0, seen = 0, from = s->first;
  bool machine = false;
  unsigned slots = sizeof(a.page_start) / sizeof(a.page_start[0]);
  if (!part)
    memset(a.page_start, 0, sizeof a.page_start);
  else if (part <= slots && a.page_start[part - 1]) {
    seen = begin;
    from = a.page_start[part - 1];
  }
  previous_t prev = {0};
  /* A detail page can start right on a changed F0 position. Its predecessor
   * supplies the baseline but must never be displayed twice. */
  if (idx->inferred && from > 1) {
    record_t before;
    if (seek_row(f, from - 1) && get(f, &before) && before.tag == FRAME)
      legacy_motion(&prev, &before);
  }
  if (seek_row(f, from)) {
    for (unsigned i = from; i < s->end && seen < stop; i++) {
      record_t r;
      if (!get(f, &r) || r.tag != FRAME)
        break;
      if (idx->inferred ? !legacy_motion(&prev, &r) : !(r.sample.flags & PLOT))
        continue;
      unsigned raw = seen++;
      if (!part && raw % PAGE == 0 && raw / PAGE < slots)
        a.page_start[raw / PAGE] = i;
      if (raw < begin)
        continue;
      bool mcs = idx->inferred || (r.sample.flags & MACHINE);
      if (n && mcs != machine) {
        fclose(f);
        return false;
      }
      machine = mcs;
      unsigned dst = part || s->count <= PAGE ? raw - begin
                                              : (uint64_t)raw * PAGE / s->count;
      if (dst >= PAGE)
        break;
      if (dst == n || r.sample.point.dot.s10 > a.view[dst].dot.s10) {
        a.view[dst] = r.sample.point;
        if (machine)
          memcpy(a.view[dst].dot.xyz, r.sample.mcs, sizeof a.view[dst].dot.xyz);
      }
      if (dst == n)
        n++;
    }
  }
  fclose(f);
  if (!n || seen != stop)
    return false;
  a.ui.shown = n;
  a.ui.machine = machine;
  a.ui.total = s->count;
  a.ui.part = part;
  a.ui.stage = H_PLOT;
  return true;
}
static bool plot_matches(unsigned serial) {
  return a.shown.stage == H_PLOT && a.shown.serial == serial && a.view;
}
bool wm_history_points(uint32_t serial, wm_dot_t *dst, unsigned n) {
  for (unsigned i = 0; i < n;) {
    ENTER();
    if (!plot_matches(serial) || n > a.shown.shown) {
      EXIT();
      return false;
    }
    unsigned end = i + 16 < n ? i + 16 : n;
    while (i < end) {
      dst[i] = a.view[i].dot;
      i++;
    }
    EXIT();
  }
  return true;
}
bool wm_history_bands(uint32_t serial, unsigned i, uint8_t *dst) {
  ENTER();
  bool ok = plot_matches(serial) && i < a.shown.shown;
  if (ok)
    memcpy(dst, a.view[i].bands, WM_BANDS);
  EXIT();
  return ok;
}
static void menu(void) {
  wm_history_t *h = &a.ui;
  const index_t *idx = &a.read;
  h->job = idx->id;
  h->partial = idx->partial;
  h->example = idx->header.head.example;
  memcpy(h->program, idx->header.head.name, 64);
  memset(h->rows, 0, sizeof h->rows);
  memset(a.row_id, 0, sizeof a.row_id);
  unsigned count = 0;
  if (h->stage == H_TOOLS) {
    h->tool = 0;
    /* Tools in first-use order. Multiple sections on the same tool are
     * separate choices, including a second visit after a tool change. */
    for (unsigned i = 0; i < idx->count; i++) {
      const section_t *s = &idx->sec[i];
      unsigned j = 0;
      while (j < i && idx->sec[j].tool != s->tool)
        j++;
      if (j < i)
        continue;
      unsigned slot = count++ - h->page * 4;
      if (slot >= 4)
        continue;
      a.row_id[slot] = i;
      h->rows[slot].number = s->tool;
      memcpy(h->rows[slot].label, s->title, 64);
      for (j = i; j < idx->count; j++)
        if (idx->sec[j].tool == s->tool)
          h->rows[slot].count++;
    }
  } else if (h->stage == H_OPS) {
    for (unsigned i = 0; i < idx->count; i++) {
      const section_t *s = &idx->sec[i];
      if (s->tool != h->tool)
        continue;
      unsigned slot = count++ - h->page * 4;
      if (slot >= 4)
        continue;
      a.row_id[slot] = i;
      h->rows[slot].number = i + 1;
      h->rows[slot].count = s->count;
      if (idx->count && idx->sec[idx->count - 1].run > 1) {
        if (s->title[0])
          snprintf(h->rows[slot].label, 64, "#%u %.48s", (unsigned)s->run,
                   s->title);
        else
          snprintf(h->rows[slot].label, 64, "#%u L%u", (unsigned)s->run,
                   (unsigned)s->line);
      } else if (s->title[0]) {
        memcpy(h->rows[slot].label, s->title, 64);
      } else {
        snprintf(h->rows[slot].label, 64, "L%u", (unsigned)s->line);
      }
    }
  } else if (h->stage == H_PARTS) {
    const section_t *s = &idx->sec[a.section];
    count = 1 + (s->count + PAGE - 1) / PAGE;
    for (unsigned slot = 0; slot < 4; slot++) {
      unsigned part = h->page * 4 + slot;
      if (part >= count)
        break;
      a.row_id[slot] = part;
      h->rows[slot].number = part;
      h->rows[slot].count = part ? s->count - (part - 1) * PAGE : s->count;
      if (part && h->rows[slot].count > PAGE)
        h->rows[slot].count = PAGE;
    }
  }
  h->pages = (count + 3) / 4;
}
static void open_job(unsigned id) {
  wm_history_t *h = &a.ui;
  *h = (wm_history_t){.serial = h->serial, .stage = H_TOOLS, .disk = a.disk};
  clear(&a.read);
  if (id) {
    h->disk = H_INDEXING;
    h->job = id;
    publish();
    h->disk = load_index(id) ? a.disk : H_IO;
  }
  menu();
  publish();
}
static void manager_clear(void);
static void browse(enum wm_hcmd cmd) {
  wm_history_t *h = &a.ui;
  if (cmd == H_CLOSE) {
    manager_clear();
    h->stage = H_TOOLS;
    h->job = 0;
    publish();
    clear(&a.read);
    free(a.view);
    a.view = NULL;
    return;
  }
  if (cmd == H_OPEN || cmd == H_OLDER || cmd == H_NEWER) {
    unsigned id = cmd == H_OPEN    ? a.newest
                  : cmd == H_OLDER ? find_job(h->job, 0)
                                   : find_job(0, h->job);
    if (a.active && a.w.index.id == id)
      id = find_job(id, 0);
    if (cmd != H_OPEN && (!id || id == h->job))
      return;
    manager_clear();
    open_job(id);
    return;
  } else if (cmd == H_BACK) {
    if (h->stage == H_PLOT) {
      if (h->total > PAGE)
        h->stage = H_PARTS;
      else
        h->stage = H_OPS;
    } else if (h->stage == H_PARTS) {
      h->stage = H_OPS;
      h->page = a.op_page;
    } else if (h->stage == H_OPS) {
      h->stage = H_TOOLS;
      h->page = a.tool_page;
    }
  } else if (cmd == H_UP) {
    if (h->page)
      h->page--;
  } else if (cmd == H_DOWN) {
    if (h->page + 1 < h->pages)
      h->page++;
  } else if (cmd >= H_ROW0 && cmd <= H_ROW3) {
    unsigned slot = cmd - H_ROW0;
    if (!h->rows[slot].count)
      return;
    unsigned i = a.row_id[slot];
    if (h->stage == H_TOOLS) {
      a.tool_page = h->page;
      h->tool = a.read.sec[i].tool;
      h->stage = H_OPS;
      h->page = 0;
    } else if (h->stage == H_OPS || h->stage == H_PARTS) {
      bool op = h->stage == H_OPS;
      if (op) {
        a.op_page = h->page;
        a.section = i;
        memcpy(h->title, h->rows[slot].label, 64);
        if (a.read.sec[i].count > PAGE)
          h->page = 0;
      }
      h->disk = H_INDEXING;
      publish();
      bool loaded = load_page(op ? 0 : i);
      h->disk = loaded ? a.disk : H_IO;
      if (loaded) {
        publish();
        return;
      }
    }
  }
  menu();
  publish();
}
static bool submit(enum wm_hcmd cmd, unsigned serial) {
  ENTER();
  bool ready =
      (!serial || serial == a.shown.serial) && (!a.command || cmd == H_CLOSE);
  if (ready) {
    a.command_serial = serial;
    a.command = cmd;
  }
  EXIT();
  return ready;
}
bool wm_history_request(enum wm_hcmd cmd) {
  return cmd > H_NONE && cmd <= H_CLOSE && submit(cmd, 0);
}
bool wm_manage(enum wm_hcmd cmd, unsigned serial) {
  return serial && (cmd >= H_MANAGE || (cmd >= H_ROW0 && cmd <= H_ROW3)) &&
         submit(cmd, serial);
}
int wm_history_status(char *dst, size_t cap) {
  wm_history_t h = wm_history_view();
  wm_recorder_t rec = wm_record_snapshot();
  return snprintf(
      dst, cap,
      "disk=%d free_mb=%u writing=%d frames=%u lost=%u saved=%u "
      "stage=%d job=%u tool=%u points=%u part=%u volume_kib=%u free_kib=%u "
      "rec=%d batch=%u accepted=%u maintenance=%d",
      (int)a.disk, (unsigned)a.space, (int)a.active, (unsigned)a.written,
      (unsigned)a.lost, (unsigned)a.committed, h.stage, h.job, h.tool, h.total,
      h.part, (unsigned)a.volume_kib, (unsigned)a.free_kib, (int)rec.state,
      (unsigned)rec.job, (unsigned)rec.frames, (int)a.maintaining);
}

/* Fixed numeric names only. A torn file remains downloadable byte for byte.
 * Only the browser inspects every record, the catalog reads two records. */
static enum wm_result describe(unsigned id, wm_file_t *out) {
  char path[150];
  path_for(path, id);
  struct stat st;
  if (stat(path, &st))
    return errno == ENOENT ? WM_MISSING : WM_IO;
  if (!S_ISREG(st.st_mode) || st.st_size < sizeof(record_t) ||
      st.st_size > INT32_MAX)
    return WM_IO;
  FILE *fp = fopen(path, "rb");
  if (!fp)
    return WM_IO;
  record_t r;
  bool ok = get(fp, &r) && r.tag == HEAD && r.head.id == id;
  if (ok) {
    *out = (wm_file_t){.id = id,
                       .bytes = st.st_size,
                       .partial = true,
                       .example = r.head.example != 0};
    memcpy(out->name, r.head.name, sizeof r.head.name);
    unsigned head = r.crc, tail = 0;
    if (st.st_size % sizeof r == 0 && seek_row(fp, st.st_size / sizeof r - 1) &&
        get(fp, &r) && r.tag == END) {
      out->partial = r.end.partial || r.end.lost;
      out->lost = r.end.lost;
      out->frames = r.end.samples;
      out->points = r.end.points;
      out->sections = r.end.sections;
      tail = r.crc;
    }
    snprintf(out->revision, sizeof out->revision, "%08x-%08x-%08x", out->bytes,
             head, tail);
  }
  fclose(fp);
  return ok ? WM_OK : WM_IO;
}

static enum wm_result available(void) {
  if (!a.dir[0] || a.disk == H_MISSING || a.disk == H_MOUNTING)
    return WM_IO;
  return wm_history_recording() || a.exporting ? WM_FILE_BUSY : WM_OK;
}

enum wm_result wm_catalog(unsigned before, wm_catalog_t *page) {
  if (!try_lock())
    return WM_FILE_BUSY;
  enum wm_result result = available();
  *page = (wm_catalog_t){.free_kib = a.free_kib, .volume_kib = a.volume_kib};
  if (result != WM_OK)
    goto done;
  DIR *dir = opendir(a.dir);
  if (!dir) {
    result = WM_IO;
    goto done;
  }
  unsigned ids[WM_PAGE_SIZE + 1] = {0};
  struct dirent *e;
  while ((e = readdir(dir))) {
    unsigned id = file_id(e->d_name);
    if (!id || (before && id >= before))
      continue;
    for (unsigned i = 0; i <= WM_PAGE_SIZE; ++i)
      if (id > ids[i]) {
        unsigned smaller = ids[i];
        ids[i] = id;
        id = smaller;
      }
  }
  closedir(dir);
  for (unsigned i = 0; i < WM_PAGE_SIZE && ids[i]; ++i) {
    if (describe(ids[i], &page->files[page->count]) == WM_OK)
      page->count++;
    else
      page->skipped++;
  }
  if (ids[WM_PAGE_SIZE])
    page->next = ids[WM_PAGE_SIZE - 1];
done:
  unlock();
  return result;
}

static enum wm_result match_file(unsigned id, const char *revision,
                                 wm_file_t *file) {
  if (!id || id > 99999999 || !revision)
    return WM_MISSING;
  enum wm_result result = available();
  if (result == WM_OK)
    result = describe(id, file);
  if (result == WM_OK && strcmp(revision, file->revision))
    result = WM_STALE;
  return result;
}

enum wm_result wm_export_open(unsigned id, const char *revision,
                              unsigned *size) {
  if (!try_lock())
    return WM_FILE_BUSY;
  wm_file_t file;
  enum wm_result result = match_file(id, revision, &file);
  if (result == WM_OK) {
    char path[150];
    path_for(path, id);
    a.exporting = fopen(path, "rb");
    if (!a.exporting)
      result = WM_IO;
    else
      *size = file.bytes;
  }
  unlock();
  return result;
}

bool wm_export_read(void *dst, size_t n) {
  lock_disk();
  bool ok = a.exporting && fread(dst, 1, n, a.exporting) == n;
  unlock();
  return ok;
}
void wm_export_close(void) {
  lock_disk();
  cancel_export();
  unlock();
}

/* All callers hold the volume mutex. Resolve every exact revision before
 * unlinking any item, including for the browser's one-item request. */
static enum wm_result remove_locked(wm_file_t *files, unsigned count,
                                    unsigned *removed) {
  *removed = 0;
  if (!count)
    return WM_MISSING;
  for (unsigned i = 0; i < count; ++i) {
    wm_file_t live;
    enum wm_result result = match_file(files[i].id, files[i].revision, &live);
    if (result != WM_OK)
      return result;
    files[i].bytes = live.bytes;
    if (a.read.id == live.id)
      return WM_FILE_BUSY;
  }
  for (unsigned i = 0; i < count; ++i) {
    char path[150];
    unsigned id = files[i].id;
    path_for(path, id);
    if (unlink(path))
      break;
    ++*removed;
    if (a.committed == id)
      a.committed = 0;
    ENTER();
    if (a.rec.job == id && a.rec.state == REC_SAVED)
      a.rec = (wm_recorder_t){.serial = a.rec.serial};
    EXIT();
#ifndef ESP_PLATFORM
    a.free += files[i].bytes;
#endif
  }
  if (*removed) {
    a.newest = find_job(UINT32_MAX, 0);
    maintenance();
    if (a.disk == H_FULL && a.free > RESERVE)
      a.disk = H_OK;
  }
  return *removed == count ? WM_OK : WM_IO;
}
enum wm_result wm_remove(unsigned id, const char *revision) {
  if (!revision || strlen(revision) >= sizeof(((wm_file_t *)0)->revision))
    return WM_STALE;
  if (!try_lock())
    return WM_FILE_BUSY;
  wm_file_t file = {.id = id};
  strcpy(file.revision, revision);
  unsigned removed;
  enum wm_result result = remove_locked(&file, 1, &removed);
  unlock();
  return result;
}

#include "record_manager.inc"

static void pump(uint32_t now) {
  lock_disk();
  take(now);
  ENTER();
  unsigned serial = a.command_serial;
  int cmd = atomic_exchange(&a.command, H_NONE);
  EXIT();
  if (cmd && serial) {
    if (serial == a.ui.serial)
      manage(cmd);
  } else if (cmd && (a.ui.stage < H_JOBS || cmd == H_CLOSE || cmd == H_OPEN))
    browse(cmd);
  else if (a.ui.stage == H_TOOLS && a.ui.disk == H_RECORDING && !a.active) {
    browse(H_OPEN);
  }
  unlock();
}
#ifdef ESP_PLATFORM
static void disk_task(void *ctx) {
  lock_disk();
  if (mosaico_nand_storage_mount(NULL) != ESP_OK ||
      !mount_dir("/nand/wm100", 0))
    a.disk = H_MISSING;
  unlock();
  for (;;) {
    extern uint32_t link_elapsed_ms(void);
    pump(link_elapsed_ms());
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}
void wm_history_start(void) {
  a.queue = ALLOC(QUEUE, sizeof(pending_t));
  disk_mutex = xSemaphoreCreateMutex();
  if (!disk_mutex || !a.queue ||
      xTaskCreate(disk_task, "wm_history", 12288, NULL, 2, NULL) != pdPASS) {
    a.disk = H_MISSING;
    a.ui.disk = H_MISSING;
    publish();
  }
}
#else
bool wm_history_mount(const char *path, uint64_t bytes) {
  a.queue = ALLOC(QUEUE, sizeof(pending_t));
  if (a.queue && mount_dir(path, bytes))
    return true;
  a.disk = H_MISSING;
  return false;
}
void wm_history_pump(uint32_t now) { pump(now); }
void wm_history_start(void) {
  const char *path = getenv("WM_SIM_JOBS");
  if (path)
    wm_history_mount(path, 128u << 20);
  else
    a.disk = H_OK;
}
void wm_history_stop(void) {
  manager_clear();
  cancel_export();
  if (a.w.fp)
    fclose(a.w.fp);
  clear(&a.w.index);
  clear(&a.read);
  free(a.view);
  free(a.queue);
  memset(&a, 0, sizeof a);
}
#endif
