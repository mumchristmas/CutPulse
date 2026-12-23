#pragma once
#include "archive.h"
#include "toolmap.h"

/* Producer API. No filesystem calls on either the microphone or network task.
 */
typedef struct {
  uint32_t ms, rtt, frame, op_line;
  int32_t tool, line, rpm, feed;
  int16_t temp, load[WM_AXES];
  int32_t pos[12];
  uint8_t state;
  bool finished, plot, gap, machine; /* machine selects MCS for plotted points */
  char program[64], operation[64];
} wm_observation_t;

/* Only the user opens and closes a session. Draining still owns the
 * archive but accepts no new machine observations. No file IO on the UI. */
enum wm_rec_state {
  REC_IDLE,
  REC_RUNNING,
  REC_SAVING,
  REC_SAVED,
  REC_EMPTY,
  REC_FAILED
};
typedef struct {
  enum wm_rec_state state;
  uint32_t serial, start_ms, stop_ms, frames, job, lost;
} wm_recorder_t;
bool wm_record_begin(uint32_t now);
bool wm_record_end(uint32_t now);
wm_recorder_t wm_record_snapshot(void);

void wm_history_start(void);
bool wm_history_enqueue(const wm_observation_t *v);
void wm_history_audio(const wm_spectrum_t *f);
int wm_history_status(char *dst, size_t cap);

enum wm_hcmd {
  H_NONE,
  H_OPEN,
  H_OLDER,
  H_NEWER,
  H_BACK,
  H_UP,
  H_DOWN,
  H_ROW0,
  H_ROW1,
  H_ROW2,
  H_ROW3,
  H_CLOSE,
  H_MANAGE,
  H_MULTI,
  H_REVIEW,
  H_CANCEL,
  H_CONFIRM_DELETE,
  H_DELETE0,
  H_DELETE1,
  H_DELETE2,
  H_DELETE3,
  H_LIST_UP,
  H_LIST_DOWN,
  H_LIST_EXIT,
  H_MARK_PAGE
};
enum wm_stage {
  H_TOOLS,
  H_OPS,
  H_PARTS,
  H_PLOT,
  H_JOBS,
  H_CONFIRM,
  H_DELETING
};
enum wm_disk {
  H_MOUNTING,
  H_OK,
  H_RECORDING,
  H_FULL,
  H_IO,
  H_MISSING,
  H_INDEXING,
  H_BUSY,
  H_SHORT
};
typedef struct {
  enum wm_stage stage;
  enum wm_disk disk;
  unsigned serial, job, tool, page, pages, shown, total, part, free_mb;
  bool partial, example, machine;
  char program[64], title[64];
  union {
    struct {
      char label[64];
      unsigned count, number;
    } rows[4];
    wm_file_t files[4];
  };
  bool multi, checked[4];
  unsigned selected, selected_bytes, removed;
  enum wm_result result;
} wm_history_t;
bool wm_history_request(enum wm_hcmd cmd);
/* Bind manager actions to the exact list or confirmation on screen. */
bool wm_manage(enum wm_hcmd cmd, unsigned serial);
wm_history_t wm_history_view(void);
bool wm_history_points(uint32_t serial, wm_dot_t *dst, unsigned n);
bool wm_history_bands(uint32_t serial, unsigned i, uint8_t *dst);
bool wm_history_recording(void);
bool wm_history_maintaining(void);

#ifndef ESP_PLATFORM
bool wm_history_mount(const char *path, uint64_t bytes);
void wm_history_pump(uint32_t now);
void wm_history_stop(void);
#endif
const char *wm_history_fault(void);
