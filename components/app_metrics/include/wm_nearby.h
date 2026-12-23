#pragma once
#include <stdbool.h>
#include <stdint.h>

#define WM_SN_MAX 32
#define WM_PEERS 6
typedef struct {
  uint8_t ip[4];
  char sn[WM_SN_MAX + 1];
} wm_peer_t;
typedef struct {
  wm_peer_t peers[WM_PEERS];
  uint8_t count;
  bool overflow;
  uint8_t local[4], mask[4];
} wm_nearby_t;
