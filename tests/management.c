/* Only use the empty temporary directory created by check-history.sh. */
#include "../components/app_metrics/history.c"
#include <assert.h>
static unsigned now;
static wm_history_t run(int cmd) {
  wm_history_t h = wm_history_view();
  assert(wm_manage(cmd, h.serial));
  wm_history_pump(++now);
  return wm_history_view();
}
static wm_history_t open_list(void) {
  assert(wm_history_request(H_OPEN));
  wm_history_pump(++now);
  return run(H_MANAGE);
}
static void add_job(void) {
  wm_observation_t f = {.ms = ++now,
                        .tool = 1,
                        .frame = 2,
                        .plot = true,
                        .feed = 800,
                        .program = "face.nc"};
  assert(wm_record_begin(now) && wm_history_enqueue(&f) && wm_record_end(now));
  now += 501;
  wm_history_pump(now);
}
int main(int argc, char **argv) {
  assert(argc == 2 && wm_history_mount(argv[1], 128u << 20));
  for (unsigned i = 0; i < 11; i++)
    add_job();
  wm_history_t h = open_list();
  assert(h.pages == 3 && h.files[0].id == 11 && h.files[3].id == 8);
  h = run(H_DELETE0);
  assert(h.stage == H_CONFIRM && h.selected == 1 && h.files[0].id == 11);
  unsigned stale = h.serial;
  h = run(H_CANCEL);
  assert(h.selected == 0 && h.total == 11 &&
         !wm_manage(H_CONFIRM_DELETE, stale));
  h = run(H_ROW1);
  assert(h.stage == H_TOOLS && h.job == 10);
  h = run(H_MANAGE);
  h = run(H_MULTI);
  h = run(H_MARK_PAGE);
  assert(h.selected == 4 && h.checked[0] && h.checked[3]);
  h = run(H_LIST_DOWN);
  h = run(H_MARK_PAGE);
  assert(h.selected == 8);
  h = run(H_MARK_PAGE);
  assert(h.selected == 4);
  h = run(H_LIST_DOWN);
  assert(h.page == 2 && h.files[0].id == 3 && h.files[3].id == 0);
  h = run(H_ROW1);
  h = run(H_LIST_UP);
  h = run(H_REVIEW);
  assert(h.selected == 5 && h.stage == H_CONFIRM && h.pages == 2);
  h = run(H_LIST_DOWN);
  assert(h.files[0].id == 2);
  h = run(H_CANCEL);
  assert(h.stage == H_JOBS && h.page == 1 && h.selected == 5);
  h = run(H_REVIEW);
  h = run(H_CONFIRM_DELETE);
  assert(h.removed == 5 && h.total == 6 && h.result == WM_OK && a.newest == 7 &&
         h.page == 1 && h.files[0].id == 3);
  assert(!wm_history_request(H_CONFIRM_DELETE));
  assert(wm_record_snapshot().state == REC_IDLE);
  h = run(H_LIST_UP);
  h = run(H_MULTI);
  h = run(H_ROW0);
  h = run(H_ROW1);
  h = run(H_REVIEW);
  assert(h.files[0].id == 7 && h.files[1].id == 6);
  /* A simultaneous browser deletion must not shift the user's selection. */
  assert(wm_remove(6, h.files[1].revision) == WM_OK);
  h = run(H_CONFIRM_DELETE);
  assert(h.removed == 0 && h.result == WM_MISSING && h.total == 5 &&
         h.files[0].id == 7);
  unsigned bytes;
  h = run(H_DELETE0);
  assert(wm_export_open(7, h.files[0].revision, &bytes) == WM_OK);
  h = run(H_CONFIRM_DELETE);
  assert(h.removed == 0 && h.result == WM_FILE_BUSY && a.newest == 7);
  wm_export_close();
  h = open_list();
  h = run(H_DELETE0);
  assert(wm_record_begin(now));
  h = run(H_CONFIRM_DELETE);
  assert(h.removed == 0 && h.result == WM_FILE_BUSY && a.newest == 7);
  assert(wm_record_end(now));
  wm_history_pump(++now);
  h = open_list();
  h = run(H_DELETE0);
  char filename[150];
  path_for(filename, 7);
  assert(!truncate(filename, h.files[0].bytes - 1));
  h = run(H_CONFIRM_DELETE);
  assert(h.removed == 0 && h.result == WM_STALE && h.files[0].partial);
  h = run(H_DELETE0);
  h = run(H_CONFIRM_DELETE);
  assert(h.removed == 1 && h.total == 4 && h.result == WM_OK);
  h = run(H_MULTI);
  h = run(H_MARK_PAGE);
  h = run(H_REVIEW);
  h = run(H_CONFIRM_DELETE);
  assert(h.removed == 4 && h.total == 0 && h.pages == 0 && !a.newest);
  h = run(H_LIST_EXIT);
  assert(!h.job && h.stage == H_TOOLS);
  add_job();
  assert(a.newest == 12);
  wm_history_stop();
  puts("PASS management: cancel, stale tap, open, multi, page toggle, "
       "cross-page review,"
       " deletion, web conflict, revision change, writer and export guards, "
       "empty list");
}
