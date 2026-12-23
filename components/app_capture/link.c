#include "link.h"
#include "discovery.h"
#include "edge.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "history.h"
#include "lwip/sockets.h"
#include "pace.h"
#include "preferences.h"
#include "toolmap.h"
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define LIMIT 16384
#define DATA_CAP (4 * 1024 * 1024)
#define CLOCK_CAP (512 * 1024)
static struct {
  edge_t *edge;
  char *rx;
  uint8_t *data, *clock;
  atomic_int bytes, ticks, period, state;
  atomic_bool active, online, usb_full, requested_search;
  atomic_uint received;
  uint64_t epoch;
  int fragment;
  uint32_t live_epoch, batch;
  bool last_finish, network;
  wm_settings_t settings, requested;
  char pin[WM_SN_MAX + 1];
  wm_nearby_t near;
  unsigned searches;
  bool bound;
  enum wm_save save;
  TaskHandle_t worker;
  uint32_t last_motion;
  unsigned target_hz;
  wm_load_t ui;
  portMUX_TYPE lock;
} linkmem = {.lock = portMUX_INITIALIZER_UNLOCKED};
#define L linkmem
void link_snapshot(wm_metrics_t *out) {
  portENTER_CRITICAL(&L.lock);
  out->load = L.ui;
  out->settings = L.settings;
  out->near = L.near;
  out->searches = L.searches;
  out->finding = L.requested_search;
  out->bound = L.bound;
  out->save = L.save;
  portEXIT_CRITICAL(&L.lock);
  out->now_ms = (uint32_t)((esp_timer_get_time() - L.epoch) / 1000);
  out->state = L.state;
  out->wifi = L.online;
  out->moving = L.active;
  out->samples = L.received;
  out->period_ms = L.period;
  uint32_t data = 100u * L.bytes / DATA_CAP, time = 100u * L.ticks / CLOCK_CAP;
  out->usage = L.usb_full ? 100 : (data > time ? data : time);
  if (out->state == WM_RX &&
      (!out->wifi || out->now_ms - out->load.timestamp > 1800))
    out->state = out->wifi ? WM_WAITING : WM_JOINING;
}
uint32_t link_elapsed_ms(void) {
  return (uint32_t)((esp_timer_get_time() - L.epoch) / 1000);
}
bool link_active(void) { return L.active; }
int link_preferences(char *out, size_t cap) {
  portENTER_CRITICAL(&L.lock);
  wm_settings_t s = L.settings;
  int state = L.save;
  unsigned seen = L.near.count, searches = L.searches, bound = L.bound;
  portEXIT_CRITICAL(&L.lock);
  return snprintf(out, cap,
                  "ip=%u.%u.%u.%u port=%u base=%u fixed=%u idle=%u boost=%u "
                  "save=%d bound=%u searches=%u seen=%u",
                  s.ip[0], s.ip[1], s.ip[2], s.ip[3], s.port, s.base, s.fixed,
                  wm_target_hz(&s, false, false), wm_target_hz(&s, true, true),
                  state, bound, searches, seen);
}
bool link_discover(void) {
  if (!L.worker || !L.online || L.state < 0 || L.active ||
      wm_history_recording())
    return false;
  if (!atomic_exchange(&L.requested_search, true))
    xTaskNotifyGive(L.worker);
  return true;
}
bool link_configure(const wm_settings_t *settings) {
  if (!L.worker || !wm_valid_settings(settings))
    return false;
  portENTER_CRITICAL(&L.lock);
  bool ok = L.save != WM_SAVING;
  if (ok) {
    L.requested = *settings;
    L.save = WM_SAVING;
  }
  portEXIT_CRITICAL(&L.lock);
  if (ok)
    xTaskNotifyGive(L.worker);
  return ok;
}
/* Only the network task changes the endpoint, between complete transactions.
 * A throttling change keeps both the socket and the adaptive timer intact. */
static bool apply_settings(void) {
  portENTER_CRITICAL(&L.lock);
  bool pending = L.save == WM_SAVING;
  wm_settings_t next = L.requested;
  portEXIT_CRITICAL(&L.lock);
  if (!pending)
    return false;
  bool moving = L.active || wm_history_recording() ||
                (L.last_motion && link_elapsed_ms() - L.last_motion < 700);
  bool reconnect = !wm_same_address(&L.settings, &next);
  enum wm_save result = WM_BUSY;
  if (wm_can_switch(&L.settings, &next, moving))
    result = wm_store_preferences(&next, reconnect ? "" : L.pin);
  if (result != WM_APPLIED)
    reconnect = false;
  if (reconnect && L.network) {
    L.state = L.online ? WM_WAITING : WM_JOINING;
    L.period = 0;
    L.live_epoch++;
    L.last_finish = false;
    memset(L.edge, 0, sizeof *L.edge);
    wm_map_detach();
  }
  portENTER_CRITICAL(&L.lock);
  if (result == WM_APPLIED) {
    L.settings = next;
    if (reconnect) {
      L.pin[0] = 0;
      L.bound = false;
    }
    if (reconnect && L.network)
      memset(&L.ui, 0, sizeof L.ui);
  }
  L.save = result;
  portEXIT_CRITICAL(&L.lock);
  return reconnect;
}
int link_status(char *out, size_t cap) {
  return snprintf(out, cap, "state=%d samples=%d bytes=%d ms=%d active=%d",
                  L.state, L.ticks > 0 ? (L.ticks - 4) / 4 : 0, L.bytes,
                  L.period, L.active);
}
int link_read(unsigned index, unsigned offset, void *out, size_t cap) {
  unsigned end = index ? L.ticks : L.bytes;
  if (offset >= end)
    return 0;
  if (cap > end - offset)
    cap = end - offset;
  memcpy(out, (index ? L.clock : L.data) + offset, cap);
  return cap;
}
static int ingest(uint32_t ms, bool gap, uint32_t rtt) {
  wm_recorder_t rec = wm_record_snapshot();
  bool replay = L.state == WM_REPLAY;
  bool within = rec.state == REC_RUNNING && ms - rtt / 2 >= rec.start_ms;
  bool first = within && rec.serial != L.batch;
  /* Preview uses the same read-only parser. A new manual batch always
   * restarts the USB delta stream with a complete keyframe. */
  int len = edge_push(L.edge, L.rx, ms, gap || first);
  if (len < 0)
    return -1;
  bool save = replay;
  L.received++;
  if (L.online) {
    const snapshot_t *s = &L.edge->now;
    wm_observation_t obs = {.ms = ms - rtt / 2,
                            .rtt = rtt,
                            .frame = s->map_frame,
                            .op_line = s->op_line,
                            .tool = s->tool,
                            .line = s->line,
                            .rpm = s->rpm,
                            .feed = s->feed,
                            .temp = s->temp,
                            .state = s->status,
                            .finished = s->finished,
                            .plot = s->map_point,
                            .machine = s->machine,
                            .gap = gap};
    memcpy(obs.program, s->program, sizeof obs.program);
    memcpy(obs.operation, s->operation, sizeof obs.operation);
    memcpy(obs.pos, s->pos, sizeof obs.pos);
    memcpy(obs.load, s->load, sizeof obs.load);
    save = within && wm_history_enqueue(&obs);
    if (save && first) {
      L.batch = rec.serial;
      L.live_epoch++;
      L.last_finish = false;
      wm_map_detach();
    }
    if (s->finished && !L.last_finish)
      L.live_epoch++;
    L.last_finish = s->finished;
    // Use the same coordinate source as WMJ replay, before USB suppression.
    if (save && s->map_point) {
      uint32_t frame = s->map_frame ^ (0x9e3779b9u * L.live_epoch);
      if (s->machine)
        wm_map_machine(obs.ms, frame, s->tool > 0 ? s->tool : 0, s->pos,
                       s->feed, s->load[0], rtt <= 150);
      else
        wm_map_add(obs.ms, frame, s->tool, s->pos + 6, s->feed, s->load[0],
                   rtt <= 150);
    }
    portENTER_CRITICAL(&L.lock);
    L.ui.rpm = s->rpm;
    L.ui.feed = s->feed;
    wm_accumulate(&L.ui, ms, s->load);
    L.ui.line = s->line;
    L.ui.tool = s->tool;
    portEXIT_CRITICAL(&L.lock);
  }
  if (save && !L.usb_full) {
    if (L.bytes + len > DATA_CAP || L.ticks + 4 > CLOCK_CAP) {
      // USB snapshots are a bounded prefix. Never stop the WMJ writer.
      L.usb_full = true;
      if (replay)
        return -1;
    } else {
      if (len) {
        memcpy(L.data + L.bytes, L.edge->frame, len);
        L.bytes += len;
      }
      memcpy(L.clock + L.ticks, &ms, 4);
      L.ticks += 4;
    }
  }
  portENTER_CRITICAL(&L.lock);
  wm_settings_t profile = L.settings;
  portEXIT_CRITICAL(&L.lock);
  L.target_hz = wm_target_hz(&profile, L.edge->moving, L.edge->boost);
  L.period = wm_period_ms(L.target_hz);
  if (L.online && L.edge->moving)
    L.last_motion = ms;
  L.active = L.edge->moving;
  return len;
}
/* Test input is accepted only on an unconfigured board. */
int link_replay(const uint8_t *buf, size_t n) {
  if ((L.state != 0 && L.state != 5) || n <= 5 || n - 5 > LIMIT - L.fragment)
    return -1;
  uint32_t ms;
  memcpy(&ms, buf, 4);
  if (buf[4] & 2)
    L.fragment = 0;
  memcpy(L.rx + L.fragment, buf + 5, n - 5);
  L.fragment += n - 5;
  if (!(buf[4] & 1))
    return 0;
  L.rx[L.fragment] = 0;
  L.fragment = 0;
  L.state = 5;
  int len = ingest(ms, false, 0);
  L.active = false;
  return len;
}
static bool transfer(int fd, void *buf, int n, bool tx) {
  char *p = buf;
  int64_t until = esp_timer_get_time() + 2000000;
  while (n > 0) {
    if (esp_timer_get_time() > until)
      return false;
    int r = tx ? send(fd, p, n, 0) : recv(fd, p, n, 0);
    if (r <= 0)
      return false;
    n -= r;
    p += r;
  }
  return true;
}
/* A stale address may have a long TCP SYN retry timeout. Limit the handshake
 * separately from the stream timeouts and service pending edits promptly. */
static bool connect_machine(int fd, const struct sockaddr_in *addr) {
  int flags = fcntl(fd, F_GETFL, 0);
  if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
    return false;
  int rc = connect(fd, (const struct sockaddr *)addr, sizeof *addr);
  if (rc < 0 && errno != EINPROGRESS)
    return false;
  int64_t until = esp_timer_get_time() + 2000000;
  while (rc < 0) {
    portENTER_CRITICAL(&L.lock);
    bool changed = L.save == WM_SAVING;
    portEXIT_CRITICAL(&L.lock);
    if (changed || !L.online || esp_timer_get_time() >= until)
      return false;
    fd_set writable, errors;
    FD_ZERO(&writable);
    FD_SET(fd, &writable);
    errors = writable;
    struct timeval tv = {.tv_usec = 100000};
    int ready = select(fd + 1, NULL, &writable, &errors, &tv);
    if (ready < 0)
      return false;
    if (!ready)
      continue;
    int err = 0;
    socklen_t len = sizeof err;
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err ||
        !FD_ISSET(fd, &writable))
      return false;
    break;
  }
  return fcntl(fd, F_SETFL, flags) == 0;
}
static bool pending_edit(void) {
  portENTER_CRITICAL(&L.lock);
  bool result = L.save == WM_SAVING;
  portEXIT_CRITICAL(&L.lock);
  return result;
}

/* One application-level discovery packet on the station interface. No probes
 * to individual LAN addresses. Stop collecting replies before opening TCP. */
static void discover(wm_nearby_t *near) {
  *near = (wm_nearby_t){0};
  esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  esp_netif_ip_info_t net;
  if (!sta || esp_netif_get_ip_info(sta, &net) != ESP_OK || !net.ip.addr ||
      !net.netmask.addr)
    return;
  memcpy(near->local, &net.ip.addr, 4);
  memcpy(near->mask, &net.netmask.addr, 4);
  struct sockaddr_in local = {.sin_family = AF_INET,
                              .sin_addr.s_addr = net.ip.addr};
  struct sockaddr_in dst = {.sin_family = AF_INET,
                            .sin_port = htons(WM_DISCOVERY_PORT),
                            .sin_addr.s_addr = net.ip.addr | ~net.netmask.addr};
  int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (fd < 0)
    return;
  int yes = 1;
  struct timeval timeout = {.tv_usec = 100000};
  if (!bind(fd, (struct sockaddr *)&local, sizeof local) &&
      !setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof yes) &&
      !setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) &&
      sendto(fd, WM_DISCOVER, sizeof(WM_DISCOVER) - 1, 0,
             (struct sockaddr *)&dst, sizeof dst) == sizeof(WM_DISCOVER) - 1) {
    int64_t until = esp_timer_get_time() + 900000;
    for (unsigned i = 0;
         i < 32 && L.online && !pending_edit() && esp_timer_get_time() < until;
         i++) {
      struct sockaddr_in src = {0};
      socklen_t size = sizeof src;
      char packet[513];
      int n = recvfrom(fd, packet, sizeof packet, 0, (struct sockaddr *)&src,
                       &size);
      if (n <= 0 || n > 512 || memchr(packet, 0, n))
        continue;
      packet[n] = 0;
      wm_offer(near, (uint8_t *)&src.sin_addr.s_addr, packet);
    }
  }
  close(fd);
}

static void refresh_peers(wm_nearby_t *near) {
  discover(near);
  portENTER_CRITICAL(&L.lock);
  L.near = *near;
  L.searches++;
  L.requested_search = false;
  portEXIT_CRITICAL(&L.lock);
}
static bool exchange(int fd, const char *body) {
  uint8_t request[64];
  size_t n = strlen(body);
  if (n > sizeof request - 4)
    return false;
  uint32_t len = htonl(n);
  memcpy(request, &len, 4);
  memcpy(request + 4, body, n);
  if (!transfer(fd, request, n + 4, true) || !transfer(fd, &len, 4, false))
    return false;
  len = ntohl(len);
  if (!len || len > LIMIT || !transfer(fd, L.rx, len, false) ||
      memchr(L.rx, 0, len))
    return false;
  L.rx[len] = 0;
  return true;
}

/* Promote an address only after both the serial number and a valid telemetry
 * reply. Comparing the full serial avoids mixing records after DHCP changes.
 * It is a device selector on a trusted LAN, not a secure credential. */
static void remember(const wm_settings_t *s, const char *sn) {
  if (pending_edit() || !*sn ||
      (!strcmp(L.pin, sn) && wm_same_address(&L.settings, s)))
    return;
  enum wm_save result = wm_store_preferences(s, sn);
  portENTER_CRITICAL(&L.lock);
  L.settings = *s;
  strcpy(L.pin, sn);
  L.bound = true;
  if (result != WM_APPLIED && L.save != WM_SAVING)
    L.save = result;
  portEXIT_CRITICAL(&L.lock);
}

static void poll_task(void *arg) {
  struct timeval tv = {.tv_sec = 2};
  bool failed = false;
  unsigned attempts = 0;
  int64_t search_at = 0;
  for (;;) {
    if (apply_settings()) {
      failed = false;
      attempts = 0;
      search_at = 0;
    }
    if (!L.online || L.state < 0 || wm_history_recording())
      L.requested_search = false;
    if (!L.network || L.state < 0) {
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      continue;
    }
    L.active = false;
    if (!L.online) {
      L.state = WM_JOINING;
      search_at = 0;
      attempts = 0;
      if (!ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000)) && !L.online)
        esp_wifi_connect();
      continue;
    }
    L.state = WM_WAITING;
    wm_settings_t target = L.settings;
    bool manual = wm_valid_settings(&target);
    const char *expected = L.pin;
    wm_nearby_t nearby;
    int64_t now = esp_timer_get_time();
    bool search =
        L.requested_search ||
        ((!manual || failed || (!*L.pin && !attempts)) && now >= search_at);
    if (search) {
      refresh_peers(&nearby);
      search_at = now + (++attempts < 5 ? 3000000 : 60000000);
      if (pending_edit() || !L.online)
        continue;
      const wm_peer_t *pick = wm_pick(&nearby, L.pin);
      if (pick && (!manual || *L.pin)) {
        memcpy(target.ip, pick->ip, 4);
        expected = pick->sn;
      }
      /* An explicitly entered IP takes priority, including on v1 migration. */
    }
    if (!wm_valid_settings(&target)) {
      int64_t remaining = search_at - esp_timer_get_time();
      if (remaining > 0)
        ulTaskNotifyTake(
            pdTRUE,
            pdMS_TO_TICKS(remaining > 3000000 ? 3000 : remaining / 1000 + 1));
      continue;
    }
    struct sockaddr_in addr = {.sin_family = AF_INET,
                               .sin_port = htons(target.port)};
    memcpy(&addr.sin_addr.s_addr, target.ip, sizeof target.ip);
    bool reconnect = false;
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000));
      continue;
    }
    wm_pacer_t pace = {0};
    bool gap = L.edge->ready;
    char observed[WM_SN_MAX + 1] = {0};
    bool first = true;
    if (!setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) &&
        !setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv) &&
        connect_machine(fd, &addr) && exchange(fd, WM_INFO) &&
        wm_identify(L.rx, expected, observed)) {
      while (L.online) {
        if (apply_settings()) {
          reconnect = true;
          break;
        }
        /* An on-demand lookup leaves the verified TCP socket intact. */
        if (L.requested_search) {
          if (L.active || wm_history_recording())
            L.requested_search = false;
          else {
            refresh_peers(&nearby);
            pace.hz = 0;
          }
          if (!L.online || pending_edit())
            continue;
        }
        int64_t start = esp_timer_get_time();
        if (!exchange(fd, "{\"action\":\"RealTimeDataReq\"}"))
          break;
        uint64_t ms = (esp_timer_get_time() - L.epoch) / 1000;
        if (ms > UINT32_MAX) {
          L.state = WM_FULL;
          break;
        }
        if (ingest(ms, gap, (esp_timer_get_time() - start) / 1000) < 0)
          break;
        if (first) {
          target.fixed = L.settings.fixed;
          target.base = L.settings.base;
          remember(&target, observed);
          attempts = 0;
          search_at = 0;
          first = false;
        }
        gap = false;
        L.state = WM_RX;
        TickType_t ticks =
            wm_wait_ticks(&pace, L.target_hz, start, esp_timer_get_time(),
                          configTICK_RATE_HZ);
        if (ulTaskNotifyTake(pdTRUE, ticks))
          pace.hz = 0;
      }
    }
    close(fd);
    L.active = false;
    if (L.state >= 0)
      L.state = WM_WAITING;
    failed = !reconnect;
    if (!reconnect && !pending_edit())
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(3000));
  }
}

static void event(void *ctx, esp_event_base_t base, int32_t id, void *data) {
  L.online = base == IP_EVENT;
}
static esp_err_t join(const app_config_wifi_t *wifi) {
  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  if (esp_netif_init() != ESP_OK || esp_event_loop_create_default() != ESP_OK ||
      !esp_netif_create_default_wifi_sta() || esp_wifi_init(&cfg) != ESP_OK ||
      esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, event,
                                 NULL) != ESP_OK ||
      esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, event, NULL) !=
          ESP_OK ||
      esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK ||
      esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK)
    return ESP_FAIL;
  wifi_config_t sta = {0};
  memcpy(sta.sta.ssid, wifi->ssid, sizeof sta.sta.ssid);
  memcpy(sta.sta.password, wifi->password, sizeof sta.sta.password);
  esp_err_t res = esp_wifi_set_config(WIFI_IF_STA, &sta);
  explicit_bzero(&sta, sizeof sta);
  if (res != ESP_OK || esp_wifi_start() != ESP_OK)
    return ESP_FAIL;
  return esp_wifi_connect();
}
void link_start(const app_config_wifi_t *wifi) {
  L.save = wm_load_preferences(&L.settings, L.pin);
  L.bound = *L.pin != 0;
  L.state = -1;
  L.epoch = esp_timer_get_time();
  L.data = heap_caps_malloc(DATA_CAP, MALLOC_CAP_SPIRAM);
  L.clock = heap_caps_malloc(CLOCK_CAP, MALLOC_CAP_SPIRAM);
  L.edge = heap_caps_calloc(1, sizeof(edge_t), MALLOC_CAP_SPIRAM);
  L.rx = heap_caps_malloc(LIMIT + 1, MALLOC_CAP_SPIRAM);
  if (!L.data || !L.clock || !L.edge || !L.rx)
    return;
  memcpy(L.data, "WME2", 4);
  memcpy(L.clock, "WMT1", 4);
  L.bytes = L.ticks = 4;
  L.network = wifi && join(wifi) == ESP_OK;
  L.state = !wifi ? WM_UNCONFIGURED : L.network ? WM_JOINING : WM_WIFI_FAIL;
  /* Preferences also work before Wi-Fi provisioning. */
  if (xTaskCreate(poll_task, "wm_poll", 12288, NULL, 4, &L.worker) != pdPASS)
    L.state = WM_WIFI_FAIL;
}
