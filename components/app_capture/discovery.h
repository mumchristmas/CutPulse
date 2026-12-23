#pragma once
#include "wm_nearby.h"

#define WM_DISCOVER "{\"action\":\"discovery\"}"
#define WM_INFO "{\"action\":\"GetMachineInfoReq\"}"
#define WM_DISCOVERY_PORT 30000

/* All addresses are in network byte order. A UDP reply is only a hint. */
bool wm_offer(wm_nearby_t *near, const uint8_t src[4], const char *reply);
const wm_peer_t *wm_pick(const wm_nearby_t *near, const char *pinned);
bool wm_identify(const char *reply, const char *expected,
                 char sn[WM_SN_MAX + 1]);
