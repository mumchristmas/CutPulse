#pragma once
enum wm_action { ACCESS_POLL, ACCESS_ENABLE, ACCESS_DISABLE };
enum wm_service { WEB_OFF, WEB_STARTING, WEB_ON, WEB_NO_WIFI, WEB_ERROR };
typedef struct {
  enum wm_service state;
  unsigned code;
  char url[32];
} wm_access_t;
