#include "edge.h"
#include "cJSON.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#define GET cJSON_GetObjectItemCaseSensitive
static bool num(const cJSON *x, double scale, int32_t *out) {
  if (!cJSON_IsNumber(x))
    return false;
  double v = nearbyint(x->valuedouble * scale);
  if (!isfinite(v) || v < INT32_MIN || v > INT32_MAX)
    return false;
  *out = (int32_t)v;
  return true;
}
/* Only inspect the controller's current block, not the look-ahead line
 * number. A short modal look-back also excludes XYZ-only G0 continuations. */
static int motion(const char *line, bool *axis) {
  int result = -1;
  for (const char *p = line; *p && *p != ';'; p++) {
    if (*p == '(') {
      p = strchr(p, ')');
      if (!p)
        break;
    } else if (axis && strchr("XYZACxyzac", *p)) {
      char *end;
      strtod(p + 1, &end);
      if (end != p + 1 || p[1] == '#' || p[1] == '[')
        *axis = true;
    } else if (*p == 'G' || *p == 'g' || *p == 'M' || *p == 'm') {
      char *end;
      double value = strtod(p + 1, &end);
      if (end == p + 1)
        continue;
      if (*p == 'G' || *p == 'g') {
        if (value == 0 || value == 28 || value == 30 || value == 49 ||
            value == 53 || value == 68.2 || value == 69)
          return 0;
        if (value == 1 || value == 2 || value == 3 || value == 76)
          result = 1;
      } else if (value == 6 || value == 654 || value == 30)
        return 0;
      p = end - 1;
    }
  }
  return result;
}
static bool program_move(cJSON *program, bool stopped) {
  const char *line = cJSON_GetStringValue(GET(program, "curProgram"));
  if (!line || !*line)
    return false;
  bool axis = false;
  int mode = motion(line, stopped ? &axis : NULL);
  /* At zero RPM a moving axis can also accompany an old program comment,
   * a spindle stop or another non-motion block. */
  if (stopped && !axis)
    return false;
  if (mode >= 0)
    return mode;
  cJSON *lines = GET(GET(program, "currentLines"), "lines"), *item;
  cJSON_ArrayForEach(item, lines) {
    const char *v = cJSON_GetStringValue(item);
    if (!v)
      continue;
    if (!strcmp(v, line))
      return mode != 0;
    int prev = motion(v, NULL);
    if (prev >= 0)
      mode = prev;
  }
  return true;
}
static uint32_t mix(uint32_t h, const char *s) {
  while (*s)
    h = (h ^ (uint8_t)*s++) * 16777619u;
  return h;
}
static bool mapping(snapshot_t *s, cJSON *d, cJSON *p, int status) {
  if (status != 1 || s->tool <= 0 || s->tool > UINT16_MAX || s->rpm < 0 ||
      s->feed <= 0 || s->feed > UINT16_MAX || s->line < 0)
    return false;
  if (!s->line) {
    /* The built-in probe cycle can keep a previous program's name and
     * isFinish bit. Other automatic line-zero moves include tool changes. */
    int32_t type;
    const char *line = cJSON_GetStringValue(GET(p, "curProgram"));
    if (s->rpm || (line && motion(line, NULL) == 0) ||
        (s->tool != 33 &&
         (!num(GET(GET(d, "toolInfo"), "toolType"), 1, &type) || type != 99)))
      return false;
    s->machine = true;
    s->map_frame = 1;
    return true;
  }
  if (!program_move(p, !s->rpm))
    return false;
  cJSON *o = GET(d, "originOffset");
  const char *name = cJSON_GetStringValue(GET(p, "name")),
             *index = cJSON_GetStringValue(GET(o, "index"));
  if (!name || !*name || !index || !*index)
    return false;
  uint32_t h = mix(mix(2166136261u, name), index);
  for (int i = 0; i < 6; i++) {
    int32_t x;
    if (!num(cJSON_GetArrayItem(GET(o, "offset"), i), 1000, &x))
      return false;
    h = (h ^ (uint32_t)x) * 16777619u;
    int rotary = s->pos[i < 3 ? i + 3 : i + 6];
    h = (h ^ (uint32_t)rotary) * 16777619u;
  }
  int32_t cs;
  if (!num(GET(d, "csType"), 1, &cs))
    return false;
  /* Reserve the low half for distinct machine-coordinate paths. */
  s->map_frame = ((h ^ (uint32_t)cs) * 16777619u) | 0x80000000u;
  return true;
}
/* Fusion emits standalone parenthesized operation names. Only consider
 * comments already reached. Most interpolation blocks have no such comment:
 * carry the last heading across windows but never across program changes. */
static void heading(snapshot_t *s, cJSON *p, int status) {
  const char *name = cJSON_GetStringValue(GET(p, "name"));
  if (!name)
    name = "";
  if (strncmp(name, s->program, sizeof s->program - 1) || s->finished ||
      (s->line > 0 && s->line < s->op_line)) {
    s->op_line = 0;
    s->operation[0] = 0;
  }
  size_t len = strlen(name);
  if (len >= sizeof s->program)
    len = sizeof s->program - 1;
  memcpy(s->program, name, len);
  s->program[len] = 0;
  s->status = status;
  cJSON *finish = GET(p, "isFinish");
  s->finished =
      cJSON_IsTrue(finish) || (cJSON_IsNumber(finish) && finish->valueint == 1);
  cJSON *w = GET(p, "currentLines"), *item;
  int32_t idx;
  if (s->line <= 0 || !num(GET(w, "startLine"), 1, &idx) || idx < 0 ||
      idx > s->line)
    return;
  cJSON_ArrayForEach(item, GET(w, "lines")) {
    if (idx > s->line || idx == INT32_MAX)
      break;
    int32_t pos = idx++;
    const char *v = cJSON_GetStringValue(item);
    if (!v || pos <= s->op_line)
      continue;
    while (*v == ' ' || *v == '\t')
      v++;
    if (*v++ != '(')
      continue;
    const char *end = strrchr(v, ')');
    if (!end || end - v < 1 || *v == '=' || *v == '-' || *v == ' ' ||
        *v == '*' || *v == '#' || strstr(v, ":") || strstr(v, "：") ||
        strstr(v, "D="))
      continue;
    size_t n = end - v;
    if (n >= sizeof s->operation)
      n = sizeof s->operation - 1;
    while (n && ((unsigned char)v[n] & 0xc0) == 0x80)
      n--;
    memcpy(s->operation, v, n);
    s->operation[n] = 0;
    s->op_line = pos;
  }
}
static bool parse(snapshot_t *s, cJSON *root, bool *moving, bool *fast) {
  cJSON *a = GET(root, "action"), *d = GET(root, "data"),
        *p = GET(d, "program");
  if (!cJSON_IsString(a) || strcmp(a->valuestring, "RealTimeDataRes"))
    return false;
  int32_t tmp, rpm, status;
  cJSON *line = GET(p, "curLine");
  s->line = 0;
  if (!num(GET(d, "feed"), 1, &s->feed) ||
      (line && !cJSON_IsNull(line) && !num(line, 1, &s->line)) ||
      !num(GET(d, "spindleSpeed"), 1, &rpm) ||
      !num(GET(d, "status"), 1, &status) ||
      !num(GET(d, "spindleTemp"), 10, &tmp) || tmp < INT16_MIN ||
      tmp > INT16_MAX)
    return false;
  s->temp = tmp;
  s->rpm = rpm;
  if (!num(GET(GET(d, "toolInfo"), "toolNo"), 1, &s->tool))
    s->tool = -1;
  *moving = s->feed || rpm || status == 1;
  *fast = *moving && (!rpm || status != 1);
  for (int i = 0; i < WM_AXES; i++) {
    int source = i == WM_C_CHANNEL ? 6 : i;
    if (!num(cJSON_GetArrayItem(GET(d, "load"), source), 10, &tmp) ||
        tmp < INT16_MIN || tmp > INT16_MAX)
      return false;
    s->load[i] = tmp;
  }
  for (int i = 0; i < 12; i++)
    if (!num(cJSON_GetArrayItem(GET(d, i < 6 ? "MCS" : "WCS"), i % 6), 1000,
             &s->pos[i]))
      return false;
  s->map_frame = 0;
  s->machine = false;
  s->map_point = mapping(s, d, p, status);
  const char *fields[] = {
      "mode",        "status",       "name",      "totalLine", "isFinish",
      "toolInfo",    "originOffset", "io",        "blowLevel", "spindleSpeed",
      "spindleRate", "feedRate",     "lastError", "csType"};
  cJSON *arr = cJSON_CreateArray();
  if (!arr)
    return false;
  bool ok = true;
  for (int i = 0; i < 14 && ok; i++) {
    cJSON *v = GET((i >= 2 && i <= 4) ? p : d, fields[i]);
    if (v)
      ok = cJSON_AddItemReferenceToArray(arr, v);
    /* Early WM-100 responses omit io, blowLevel or lastError. Keep the
     * stable array indexes even when those observations are unavailable. */
    else if (i == 7 || i == 8 || i == 12)
      ok = cJSON_AddItemToArray(arr, cJSON_CreateNull());
    else
      ok = false;
  }
  ok = ok && cJSON_PrintPreallocated(arr, s->state, sizeof s->state, false);
  cJSON_Delete(arr);
  if (ok)
    heading(s, p, status);
  return ok;
}
static uint32_t crc(const uint8_t *p, int n) {
  uint32_t c = ~0u;
  while (n--) {
    c ^= *p++;
    for (int i = 0; i < 8; i++)
      c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0);
  }
  return ~c;
}
int edge_push(edge_t *e, const char *json, uint64_t ms, bool gap) {
  snapshot_t *s = &e->now, *p = &e->prev;
  bool moving, fast;
  cJSON *r = cJSON_ParseWithOpts(json, NULL, true);
  bool ok = r && parse(s, r, &moving, &fast);
  cJSON_Delete(r);
  if (!ok) {
    e->manual = false;
    return -1;
  }
  /* No handwheel switch is reported. Infer non-program motion only from
   * adjacent MCS positions. A work offset edit alone must not move the plot. */
  bool manual = s->status == 0 && (!s->line || s->finished) &&
                s->feed >= 0 && s->feed <= UINT16_MAX && s->rpm >= 0 &&
                s->tool <= UINT16_MAX;
  bool jog = manual && e->manual && !gap && e->last_tool == s->tool &&
             wm_axes_changed(e->last_mcs, s->pos);
  e->manual = manual;
  e->last_tool = s->tool;
  memcpy(e->last_mcs, s->pos, sizeof e->last_mcs);
  if (jog) {
    s->machine = s->map_point = true;
    s->map_frame = 2;
    moving = fast = true;
  }
  if (s->machine) {
    s->op_line = 0;
    s->program[0] = 0;
    strcpy(s->operation, jog ? "手动 (MCS)" : "测头 (MCS)");
  }
  bool key = !e->ready || gap || ms - e->key >= 30000,
       change = strcmp(s->state, p->state) != 0;
  if (!e->ready || gap || change || jog ||
      llabs((long long)s->line - p->line) >= 4)
    e->until = ms + 3000;
  e->moving = moving;
  e->boost = fast || ms < e->until;
  uint8_t mask = (key ? 64 : 0) | (gap ? 128 : 0), *b = e->frame;
  int n = 11;
#define FIELD(i, f)                                                            \
  if (key || memcmp(&s->f, &p->f, sizeof s->f)) {                              \
    mask |= 1 << i;                                                            \
    memcpy(b + n, &s->f, sizeof s->f);                                         \
    n += sizeof s->f;                                                          \
    memcpy(&p->f, &s->f, sizeof s->f);                                         \
  }
  FIELD(0, load)
  FIELD(1, line)
  FIELD(2, feed)
  FIELD(3, temp)
  if (key || change || s->machine || (mask & 1) || ms - e->pos >= 1000) {
    FIELD(4, pos) e->pos = ms;
  }
  if (key || change) {
    mask |= 32;
    strcpy(p->state, s->state);
    int l = strlen(s->state);
    memcpy(b + n, s->state, l);
    n += l;
  }
  if (!mask)
    return 0;
  if (key)
    e->key = ms;
  e->ready = true;
  uint16_t len = n - 11;
  memcpy(b, &ms, 8);
  b[8] = mask;
  memcpy(b + 9, &len, 2);
  uint32_t sum = crc(b, n);
  memcpy(b + n, &sum, 4);
  return n + 4;
}
