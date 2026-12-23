/* POSIX temporary folders exercise the same catalog and writer as the NAND.
 * Never pass a real recording folder as the writable argument. */
#include "../components/app_metrics/history.c"
#include <assert.h>

static unsigned now;
static wm_history_t request(int cmd) {
  assert(wm_history_request(cmd));
  wm_history_pump(now);
  return wm_history_view();
}
static void sample(unsigned tool, unsigned op, int id, bool finished) {
  now += 100;
  wm_observation_t v = {.ms = now,
                        .op_line = op,
                        .frame = 5,
                        .tool = tool,
                        .line = id + 1,
                        .rpm = 10000,
                        .feed = 1000,
                        .state = finished ? 0 : 1,
                        .finished = finished,
                        .plot = !finished,
                        .program = "cut.nc"};
  v.pos[6] = id;
  snprintf(v.operation, 64, "OP%u", op);
  wm_spectrum_t f = {.center_ms = now + 25, .rms10 = -270, .hz = 1000};
  f.bands[41] = id % 97;
  assert(wm_history_enqueue(&v));
  wm_history_audio(&f);
  wm_history_pump(now);
}
static void drain(void) {
  now += 501;
  wm_history_pump(now);
}
static void check_real(const char *src) {
  assert(wm_history_mount(src, 128u << 20));
  wm_history_t h = request(H_OPEN);
  assert(h.job == 1 && h.rows[2].number == 5);
  h = request(H_ROW2);
  assert(h.stage == H_OPS && h.rows[0].count == 32361);
  h = request(H_ROW0);
  assert(h.stage == H_PLOT && h.shown == PAGE && h.total == 32361);
  int max = 0;
  for (int i = 0; i < h.shown; i++)
    if (a.view[i].dot.s10 > max)
      max = a.view[i].dot.s10;
  assert(max == 191);
  int count = 0, present = 0;
  for (unsigned part = 1; part <= 8; part++) {
    h = request(H_BACK);
    while (h.page < part / 4)
      h = request(H_DOWN);
    h = request(H_ROW0 + part % 4);
    assert(h.stage == H_PLOT && h.part == part);
    count += h.shown;
    for (unsigned k = 0; k < h.shown; k++)
      present += a.view[k].dot.rms10 != WM_MAP_MUTE;
    if (part == 1 || part == 8)
      printf("T5 page %u points %u first X %d last X %d\n", part, h.shown,
             a.view[0].dot.xyz[0], a.view[h.shown - 1].dot.xyz[0]);
  }
  assert(count == 32361 && present > 30000);
  printf(
      "T5 all %d points in 8 pages with %d spectra, overview S peak %.1f%%\n",
      count, present, max / 10.);
  wm_history_stop();
}
int main(int argc, char **argv) {
  assert(argc >= 2);
  if (argc > 2)
    check_real(argv[2]);
  const char *path = argv[1];
  assert(wm_history_mount(path, 128u << 20));
  assert(wm_record_begin(now));
  for (int i = 0; i < 5000; i++)
    sample(3, 10, i, false);
  for (int i = 0; i < 20; i++)
    sample(3, 20, i, false);
  for (int i = 0; i < 23; i++)
    sample(1, 30, i, false);
  for (int i = 0; i < 31; i++)
    sample(3, 40, i, false);
  sample(3, 40, 31, true);
  assert(wm_record_end(now));
  drain();
  assert(!a.active && a.lost == 0 && a.committed == 1);
  wm_history_stop();
  assert(wm_history_mount(path, 100u << 20));
  wm_history_t h = request(H_OPEN);
  assert(h.job == 1 && h.rows[0].number == 3 && h.rows[0].count == 3 &&
         h.rows[1].number == 1);
  h = request(H_ROW0);
  assert(!strcmp(h.rows[2].label, "OP40") && h.rows[1].count == 20);
  h = request(H_ROW0);
  assert(h.shown == PAGE && h.total == 5000);
  h = request(H_BACK);
  assert(h.stage == H_PARTS);
  h = request(H_ROW2);
  assert(h.shown == 904);
  wm_dot_t d[904];
  uint8_t bands[96];
  assert(wm_history_points(h.serial, d, 904) && d[0].xyz[0] == 4096 &&
         d[903].xyz[0] == 4999);
  assert(wm_history_bands(h.serial, 903, bands) && bands[41] == 4999 % 97);
  request(H_CLOSE);
  assert(!wm_history_bands(h.serial, 0, bands));
  wm_catalog_t cat;
  unsigned size = 0;
  assert(wm_catalog(0, &cat) == WM_OK && cat.count == 1 && !cat.next);
  wm_file_t old = cat.files[0];
  assert(old.frames == 5075 && old.points == 5074 && !old.partial);
  assert(wm_export_open(1, old.revision, &size) == WM_OK && size == old.bytes);
  record_t first;
  assert(wm_export_read(&first, sizeof first) && valid(&first));
  assert(wm_remove(1, old.revision) == WM_FILE_BUSY);
  assert(wm_record_begin(now));
  for (unsigned i = 0; i < 230; i++)
    sample(4, 40, i, false);
  drain();
  assert(a.active);
  assert(!wm_export_read(&first, sizeof first));
  assert(wm_catalog(0, &cat) == WM_FILE_BUSY && wm_remove(1, old.revision) == WM_FILE_BUSY);
  wm_export_close();
  wm_history_stop();
  char file[256];
  snprintf(file, sizeof file, "%s/00000002.wmj", path);
  struct stat st;
  assert(!stat(file, &st) && !truncate(file, st.st_size - 38));
  assert(wm_history_mount(path, 100u << 20));
  h = request(H_OPEN);
  assert(h.partial && h.job == 2 && h.rows[0].number == 4);
  h = request(H_ROW0);
  assert(h.rows[0].count == 229);
  assert(wm_catalog(0, &cat) == WM_OK && cat.count == 2 && cat.files[0].partial);
  wm_file_t torn = cat.files[0];
  assert(wm_remove(2, torn.revision) == WM_FILE_BUSY);
  assert(wm_remove(1, "stale") == WM_STALE && wm_remove(0, "") == WM_MISSING);
  h = request(H_OLDER);
  assert(h.job == 1 && !h.partial);
  request(H_CLOSE);
  wm_history_stop();
  assert(wm_history_mount(path, RESERVE + 600));
  assert(wm_record_begin(now));
  for (int i = 0; i < 10 && wm_history_recording(); i++)
    sample(1, 50, i, false);
  drain();
  assert(a.disk == H_FULL && !a.active);
  assert(wm_record_snapshot().state == REC_FAILED && !wm_record_begin(now));
  wm_history_stop();
  assert(wm_history_mount(path, 100u << 20));
  assert(wm_remove(2, torn.revision) == WM_OK);
  assert(wm_remove(2, torn.revision) == WM_MISSING);
  for (int i=0; i<10; i++) {
    assert(wm_record_begin(now));
    sample(3, 10, i, false);
    sample(3, 10, i, true);
    assert(wm_record_end(now));
    drain();
  }
  assert(wm_catalog(0, &cat) == WM_OK && cat.count == 8 && cat.next == 6);
  assert(wm_catalog(cat.next, &cat) == WM_OK && cat.count == 4 && !cat.next);
  assert(wm_catalog(0, &cat) == WM_OK && cat.files[0].id == 13);
  assert(wm_remove(13, cat.files[0].revision) == WM_OK && a.newest == 12);
  assert(wm_record_begin(now));
  sample(3,10,1,false);
  sample(3,10,1,true);
  assert(wm_record_end(now));
  drain();
  assert(a.committed == 14);
  wm_history_stop();
  puts("PASS: list, stale, playback/recording guards, interrupted read, delete, paging");
  puts("PASS: repeated tool, different operations, first/last sample, FFT, "
       "restart, truncated tail, old job and low space");
}
