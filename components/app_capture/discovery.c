#include "discovery.h"
#include "cJSON.h"
#include <stdio.h>
#include <string.h>

#define GET cJSON_GetObjectItemCaseSensitive
static bool valid_sn(const char *sn) {
  if (!sn || strlen(sn) < 6 || strlen(sn) > WM_SN_MAX)
    return false;
  return strspn(sn, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUV"
                    "WXYZ-_") == strlen(sn);
}

/* Keep these parsers shallow even on malformed datagrams. */
static cJSON *object(const char *s) {
  unsigned depth = 0;
  if (!s || strstr(s, "\\u0000"))
    return NULL;
  for (const char *p = s; *p; p++) {
    if ((*p == '{' || *p == '[') && ++depth > 10)
      return NULL;
    if (*p == '}' || *p == ']') {
      if (!depth)
        return NULL;
      depth--;
    }
  }
  return depth ? NULL : cJSON_ParseWithOpts(s, NULL, 1);
}
static bool on_lan(const wm_nearby_t *near, const uint8_t src[4]) {
  if (!src[0] || src[0] == 127 || src[0] >= 224 || !near->mask[0] ||
      !memcmp(near->local, src, 4))
    return false;
  unsigned host = 0, inverse = 0;
  for (int i = 0; i < 4; i++) {
    uint8_t mask = near->mask[i];
    if ((near->local[i] ^ src[i]) & mask)
      return false;
    host |= src[i] & (uint8_t)~mask;
    inverse |= (uint8_t)~src[i] & (uint8_t)~mask;
  }
  return host && inverse;
}
bool wm_offer(wm_nearby_t *near, const uint8_t src[4], const char *reply) {
  if (!on_lan(near, src))
    return false;
  cJSON *root = object(reply);
  if (!root)
    return false;
  const char *sn = cJSON_GetStringValue(GET(root, "Sn"));
  const char *ip = cJSON_GetStringValue(GET(root, "Ip"));
  if (!ip)
    ip = cJSON_GetStringValue(GET(root, "Wlan0Ip"));
  char expected[16];
  snprintf(expected, sizeof expected, "%u.%u.%u.%u", src[0], src[1], src[2],
           src[3]);
  bool valid = valid_sn(sn) && ip && !strcmp(ip, expected);
  if (valid) {
    for (unsigned i = 0; i < near->count; i++) {
      wm_peer_t *p = &near->peers[i];
      if (!memcmp(p->ip, src, 4)) {
        if (strcmp(p->sn, sn))
          near->overflow = true;
        cJSON_Delete(root);
        return false;
      }
    }
    if (near->count < WM_PEERS) {
      wm_peer_t *p = &near->peers[near->count++];
      memcpy(p->ip, src, 4);
      memcpy(p->sn, sn, strlen(sn) + 1);
    } else {
      near->overflow = true;
      valid = false;
    }
  }
  cJSON_Delete(root);
  return valid;
}

const wm_peer_t *wm_pick(const wm_nearby_t *near, const char *pinned) {
  if (near->overflow || !near->count)
    return NULL;
  const wm_peer_t *match = NULL;
  for (unsigned i = 0; i < near->count; i++) {
    const wm_peer_t *p = &near->peers[i];
    if (*pinned && strcmp(pinned, p->sn))
      continue;
    if (match && strcmp(match->sn, p->sn))
      return NULL;
    if (!match)
      match = p;
  }
  return match;
}
bool wm_identify(const char *reply, const char *expected,
                 char sn[WM_SN_MAX + 1]) {
  cJSON *r = object(reply);
  if (!r)
    return false;
  const char *a = cJSON_GetStringValue(GET(r, "action"));
  const char *v =
      cJSON_GetStringValue(GET(GET(GET(r, "data"), "system"), "Sn"));
  cJSON *code = GET(r, "code");
  bool ok = a && !strcmp(a, "GetMachineInfoRes") &&
            (!code || cJSON_IsNull(code) ||
             (cJSON_IsNumber(code) && code->valuedouble == 0)) &&
            valid_sn(v) && (!*expected || !strcmp(expected, v));
  if (ok)
    memcpy(sn, v, strlen(v) + 1);
  cJSON_Delete(r);
  return ok;
}
