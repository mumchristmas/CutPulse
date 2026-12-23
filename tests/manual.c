/* Disposable POSIX mount. No mock of the WMJ recorder or its reader. */
#include "../components/app_metrics/history.c"
#include <assert.h>

int main(int argc, char **argv) {
  assert(argc == 2 && wm_history_mount(argv[1], 128u << 20));
  wm_observation_t v = {.ms = 1000,
                        .tool = 1,
                        .frame = 5,
                        .op_line = 10,
                        .feed = 800,
                        .load = {91, 10, 20, 30, 40, 67},
                        .state = 1,
                        .plot = true,
                        .line = 11,
                        .program = "face.nc",
                        .operation = "FACE"};
  wm_catalog_t cat;
  assert(!wm_history_enqueue(&v) && !wm_record_end(v.ms));
  assert(wm_record_begin(1001) && !wm_record_begin(1001));
  assert(!wm_history_enqueue(&v)); /* in-flight response predates the tap */
  assert(wm_history_recording() && wm_catalog(0, &cat) == WM_FILE_BUSY);
  assert(wm_record_end(1002));
  wm_history_pump(1003);
  assert(wm_record_snapshot().state == REC_EMPTY && a.highwater == 0);

  assert(wm_record_begin(1010));
  v.ms = 1100;
  assert(wm_history_enqueue(&v));
  v.plot = false;
  v.finished = true;
  v.state = 0;
  for (unsigned i = 0; i < 3; ++i) {
    v.ms += 100;
    assert(wm_history_enqueue(&v));
  }
  wm_history_pump(2000);
  assert(a.w.frames == 4 && a.w.index.count == 1);
  v.ms += 125000;
  v.finished = false;
  assert(wm_history_enqueue(&v));
  wm_history_pump(v.ms + 130000); /* long disconnect after long clamping */
  assert(wm_history_recording() && a.active && !a.committed);
  v.ms += 131000;
  v.plot = v.gap = true;
  v.state = 1;
  assert(wm_history_enqueue(&v));
  v.ms += 100;
  v.gap = false;
  assert(wm_history_enqueue(&v));
  assert(wm_record_end(v.ms) && !wm_record_end(v.ms));
  assert(!wm_record_begin(v.ms) && !wm_history_enqueue(&v));
  wm_history_pump(v.ms + 349);
  assert(wm_record_snapshot().state == REC_SAVING && a.w.frames == 6);
  assert(a.w.run == 2 && a.w.index.count == 2);
  assert(!strcmp(a.w.index.sec[1].program, "face.nc"));
  wm_history_pump(v.ms + 350);
  assert(!wm_history_recording() && wm_record_snapshot().state == REC_SAVED);
  assert(a.committed == 1 && a.written == 7 && a.lost == 0);
  char filename[150];
  path_for(filename, 1);
  FILE *archive = fopen(filename, "rb");
  record_t sample;
  unsigned checked = 0;
  assert(archive);
  while (get(archive, &sample)) {
    if (sample.tag != FRAME)
      continue;
    assert(sample.sample.point.dot.s10 == 91 && sample.sample.xyza[3] == 40 &&
           sample.sample.reserved == 0 && sample.sample.c == 67);
    checked++;
  }
  assert(checked == 7);
  fclose(archive);
  assert(!wm_history_enqueue(&v));
  assert(wm_catalog(0, &cat) == WM_OK && cat.count == 1 &&
         cat.files[0].frames == 7 && cat.files[0].points == 3);
  assert(wm_history_request(H_OPEN));
  wm_history_pump(v.ms + 400);
  assert(wm_history_request(H_ROW0));
  wm_history_pump(v.ms + 450);
  wm_history_t h = wm_history_view();
  assert(h.stage == H_OPS && !strcmp(h.rows[0].label, "#1 FACE") &&
         !strcmp(h.rows[1].label, "#2 FACE") && h.rows[1].count == 2);
  assert(wm_history_request(H_CLOSE));
  wm_history_pump(v.ms + 500);
  v.ms += 1000;
  assert(wm_record_begin(v.ms) && wm_history_enqueue(&v));
  assert(wm_record_end(v.ms));
  wm_history_pump(v.ms + 600);
  assert(a.committed == 2 && wm_catalog(0, &cat) == WM_OK && cat.count == 2);
  /* During the next storage traversal an entire 40-second series at
   * the maximum configured rate can wait in the PSRAM queue. */
  unsigned now = v.ms + 1100;
  a.maintaining = true;
  assert(wm_record_begin(now));
  for (unsigned i = 0; i < 800; i++) {
    v.ms = now + i * 50;
    assert(wm_history_enqueue(&v));
  }
  a.maintaining = false;
  assert(wm_record_end(v.ms));
  wm_history_pump(v.ms + 501);
  assert(wm_catalog(0, &cat) == WM_OK && cat.files[0].frames == 800 &&
         cat.files[0].lost == 0 && a.committed == 3);
  wm_history_stop();
  puts("PASS manual: disarmed motion, no empty file, repeated FACE, long idle,"
       " reconnect, drain without replies, two batches");
}
