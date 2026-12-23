#pragma once
#include "wm_metrics.h"
#include <stdbool.h>
#include <stdint.h>
typedef struct {
  int16_t load[WM_AXES], temp;
  int32_t line, feed, pos[12], rpm, tool;
  bool map_point, machine;
  uint32_t map_frame;
  char program[64], operation[64];
  int32_t op_line, status;
  bool finished;
  char state[4096];
} snapshot_t;
typedef struct {
  snapshot_t prev, now;
  /* Last successful poll, independent of the sparse USB delta anchor. */
  int32_t last_mcs[6], last_tool;
  bool manual;
  uint64_t key, pos, until;
  bool ready, moving, boost;
  uint8_t frame[4250];
} edge_t;
/* Returns WME record length, zero for unchanged, -1 for invalid. */
int edge_push(edge_t *e, const char *json, uint64_t ms, bool gap);
