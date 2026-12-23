// SPDX-License-Identifier: Apache-2.0
#include "records.h"
#include "archive.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const char html[] asm("_binary_index_html_start");
extern const char css[] asm("_binary_view_css_start");
extern const char js[] asm("_binary_view_js_start");
enum { IDLE_MS = 30 * 60 * 1000, BLOCK = 16 * 1024 };
static portMUX_TYPE gate = portMUX_INITIALIZER_UNLOCKED;
static wm_access_t published;
static TaskHandle_t supervisor;
static atomic_uint generation, last_use;
/* Odd generations are enabled. Only the supervisor creates/stops HTTPD.
 * A connection never survives an address or generation change. */
static struct {
  unsigned gen, failures, blocked;
  char ip[16], pin[9], token[33];
  wm_access_t info;
} session;

static unsigned now(void) { return (unsigned)(esp_timer_get_time() / 1000); }
static bool allowed(void) {
  unsigned last = last_use;
  return session.gen == atomic_load(&generation) && now() - last < IDLE_MS;
}
static bool header(httpd_req_t *r, const char *key, char *value, size_t cap) {
  return httpd_req_get_hdr_value_str(r, key, value, cap) == ESP_OK;
}
static esp_err_t send_text(httpd_req_t *r, const char *status, const char *s) {
  httpd_resp_set_status(r, status);
  return httpd_resp_sendstr(r, s);
}
static esp_err_t failure(httpd_req_t *r, enum wm_result result) {
  switch (result) {
  case WM_FILE_BUSY: return send_text(r, "409 Conflict", "busy");
  case WM_MISSING: return send_text(r, "404 Not Found", "missing");
  case WM_STALE: return send_text(r, "412 Precondition Failed", "changed");
  default: return send_text(r, "503 Service Unavailable", "storage");
  }
}
static esp_err_t login(httpd_req_t *r) {
  char pin[9];
  unsigned t = now();
  if (session.blocked && (int32_t)(session.blocked - t) > 0)
    return send_text(r, "429 Too Many Requests", "wait");
  session.blocked = 0;
  if (!header(r, "X-Access-Code", pin, sizeof pin) || strlen(pin) != 8 ||
      memcmp(pin, session.pin, 8)) {
    if (++session.failures >= 5) {
      session.blocked = t + 60000;
      session.failures = 0;
    }
    return send_text(r, "401 Unauthorized", "code");
  }
  session.failures = 0;
  last_use = t;
  return httpd_resp_sendstr(r, session.token);
}

static bool number(const char *s, unsigned *out) {
  if (!*s || strlen(s) > 8 || strspn(s, "0123456789") != strlen(s))
    return false;
  *out = (unsigned)strtoul(s, NULL, 10);
  return true;
}
static esp_err_t list(httpd_req_t *r) {
  unsigned before = 0;
  char raw[9];
  if (!header(r, "X-Before", raw, sizeof raw) || !number(raw, &before))
    return send_text(r, "400 Bad Request", "cursor");
  wm_catalog_t *page = heap_caps_malloc(sizeof *page, MALLOC_CAP_SPIRAM);
  if (!page)
    return failure(r, WM_IO);
  enum wm_result result = wm_catalog(before, page);
  if (result != WM_OK) {
    free(page);
    return failure(r, result);
  }
  cJSON *root = cJSON_CreateObject();
  cJSON *jobs = root ? cJSON_AddArrayToObject(root, "jobs") : NULL;
  bool ok = jobs && cJSON_AddNumberToObject(root, "free", page->free_kib) &&
            cJSON_AddNumberToObject(root, "volume", page->volume_kib) &&
            cJSON_AddNumberToObject(root, "next", page->next) &&
            cJSON_AddNumberToObject(root, "skipped", page->skipped);
  for (unsigned i = 0; ok && i < page->count; i++) {
    const wm_file_t *f = &page->files[i];
    cJSON *o = cJSON_CreateObject();
    if (!o || !cJSON_AddItemToArray(jobs, o)) {
      cJSON_Delete(o);
      ok = false;
      break;
    }
    ok = cJSON_AddStringToObject(o, "name", f->name) &&
         cJSON_AddStringToObject(o, "rev", f->revision) &&
         cJSON_AddNumberToObject(o, "id", f->id) &&
         cJSON_AddNumberToObject(o, "bytes", f->bytes) &&
         cJSON_AddNumberToObject(o, "frames", f->frames) &&
         cJSON_AddNumberToObject(o, "points", f->points) &&
         cJSON_AddNumberToObject(o, "lost", f->lost) &&
         cJSON_AddNumberToObject(o, "sections", f->sections) &&
         cJSON_AddBoolToObject(o, "example", f->example) &&
         cJSON_AddBoolToObject(o, "partial", f->partial);
  }
  free(page);
  char *body = ok ? cJSON_PrintUnformatted(root) : NULL;
  cJSON_Delete(root);
  if (!body)
    return failure(r, WM_IO);
  httpd_resp_set_type(r, "application/json");
  esp_err_t e = httpd_resp_sendstr(r, body);
  cJSON_free(body);
  return e;
}

static esp_err_t file(httpd_req_t *r) {
  char raw[9], revision[32], name[24];
  unsigned id;
  if (!header(r, "X-Job", raw, sizeof raw) || !number(raw, &id) || !id ||
      !header(r, "X-Revision", revision, sizeof revision) || !*revision)
    return send_text(r, "400 Bad Request", "job");
  snprintf(name, sizeof name, "%08u.wmj", id);
  if (r->method == HTTP_DELETE) {
    char confirm[24];
    if (!header(r, "X-Confirm", confirm, sizeof confirm) ||
        strcmp(name, confirm) || !allowed())
      return send_text(r, "412 Precondition Failed", "confirm");
    enum wm_result result = wm_remove(id, revision);
    return result == WM_OK ? httpd_resp_sendstr(r, "ok") : failure(r, result);
  }
  unsigned size = 0;
  char *buf = heap_caps_malloc(BLOCK, MALLOC_CAP_SPIRAM);
  if (!buf)
    return failure(r, WM_IO);
  enum wm_result result = wm_export_open(id, revision, &size);
  if (result != WM_OK) {
    free(buf);
    return failure(r, result);
  }
  char disposition[64];
  snprintf(disposition, sizeof disposition, "attachment; filename=\"%s\"", name);
  httpd_resp_set_hdr(r, "Content-Disposition", disposition);
  httpd_resp_set_type(r, "application/octet-stream");
  esp_err_t e = ESP_OK;
  while (size) {
    unsigned n = size > BLOCK ? BLOCK : size;
    if (!allowed() || !wm_export_read(buf, n) ||
        httpd_resp_send_chunk(r, buf, n) != ESP_OK) {
      e = ESP_FAIL; /* Missing final chunk forces a browser-side error. */
      break;
    }
    size -= n;
    last_use = now();
  }
  wm_export_close();
  free(buf);
  return e == ESP_OK ? httpd_resp_send_chunk(r, NULL, 0) : e;
}

static esp_err_t route(httpd_req_t *r) {
  char host[32], origin[48];
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  httpd_resp_set_hdr(r, "Referrer-Policy", "no-referrer");
  httpd_resp_set_hdr(r, "X-Content-Type-Options", "nosniff");
  httpd_resp_set_type(r, "text/plain; charset=utf-8");
  if (!allowed() || r->content_len ||
      !header(r, "Host", host, sizeof host) || strcmp(host, session.ip) ||
      (httpd_req_get_hdr_value_len(r, "Origin") &&
       (!header(r, "Origin", origin, sizeof origin) ||
        strcmp(origin, session.info.url))))
    return send_text(r, "403 Forbidden", "closed");
  if (!strcmp(r->uri, "/")) {
    httpd_resp_set_hdr(r, "Content-Security-Policy",
      "default-src 'self'; object-src 'none'; base-uri 'none'; "
      "frame-ancestors 'none'; form-action 'none'; img-src 'self' data:");
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    return httpd_resp_sendstr(r, html);
  }
  if (!strcmp(r->uri, "/view.js") || !strcmp(r->uri, "/view.css")) {
    bool script = r->uri[6] == 'j';
    httpd_resp_set_type(r, script ? "text/javascript; charset=utf-8"
                                  : "text/css; charset=utf-8");
    return httpd_resp_sendstr(r, script ? js : css);
  }
  if (!strcmp(r->uri, "/access"))
    return login(r);
  char token[33];
  if (!header(r, "X-Session", token, sizeof token) || strlen(token) != 32 ||
      memcmp(token, session.token, 32))
    return send_text(r, "401 Unauthorized", "expired");
  last_use = now();
  if (!strcmp(r->uri, "/api/jobs"))
    return list(r);
  if (!strcmp(r->uri, "/api/file"))
    return file(r);
  if (!strcmp(r->uri, "/api/touch"))
    return httpd_resp_sendstr(r, "ok");
  return send_text(r, "404 Not Found", "unknown");
}

static httpd_handle_t start(unsigned gen, const char *ip) {
  session.gen = gen;
  session.info.state = WEB_ON;
  session.failures = session.blocked = 0;
  session.info.code = 10000000u + esp_random() % 90000000u;
  snprintf(session.info.url, sizeof session.info.url, "http://%s", ip);
  snprintf(session.ip, sizeof session.ip, "%s", ip);
  snprintf(session.pin, sizeof session.pin, "%08u", session.info.code);
  for (unsigned i = 0; i < 4; ++i)
    snprintf(session.token + i * 8, 9, "%08x", (unsigned)esp_random());
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.stack_size = 10240;
  cfg.task_priority = 2;
  cfg.max_open_sockets = 3;
  cfg.max_req_hdr_len = 2048;
  cfg.max_resp_headers = 6;
  cfg.lru_purge_enable = true;
  cfg.send_wait_timeout = cfg.recv_wait_timeout = 4;
  httpd_handle_t server = NULL;
  if (httpd_start(&server, &cfg) != ESP_OK)
    return NULL;
  static const httpd_uri_t routes[] = {
    {.uri = "/", .method = HTTP_GET, .handler = route},
    {.uri = "/view.css", .method = HTTP_GET, .handler = route},
    {.uri = "/view.js", .method = HTTP_GET, .handler = route},
    {.uri = "/access", .method = HTTP_POST, .handler = route},
    {.uri = "/api/jobs", .method = HTTP_GET, .handler = route},
    {.uri = "/api/file", .method = HTTP_GET, .handler = route},
    {.uri = "/api/file", .method = HTTP_DELETE, .handler = route},
    {.uri = "/api/touch", .method = HTTP_POST, .handler = route}
  };
  for (unsigned i = 0; i < sizeof routes / sizeof *routes; i++)
    if (httpd_register_uri_handler(server, &routes[i]) != ESP_OK) {
      httpd_stop(server);
      return NULL;
    }
  return server;
}

static void monitor(void *arg) {
  httpd_handle_t server = NULL;
  for (;;) {
    unsigned gen = generation;
    char ip[16] = {0};
    if (gen & 1u) {
      esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
      esp_netif_ip_info_t info;
      if (sta && esp_netif_is_netif_up(sta) &&
          esp_netif_get_ip_info(sta, &info) == ESP_OK && info.ip.addr)
        snprintf(ip, sizeof ip, IPSTR, IP2STR(&info.ip));
      portENTER_CRITICAL(&gate);
      unsigned last = last_use;
      if (gen == generation && now() - last >= IDLE_MS) {
        generation = ++gen;
        published = (wm_access_t){.state = WEB_OFF};
      }
      portEXIT_CRITICAL(&gate);
    }
    if (server && (gen != session.gen || strcmp(ip, session.ip))) {
      httpd_stop(server);
      server = NULL;
      memset(&session, 0, sizeof session);
    }
    if ((gen & 1u) && gen == generation) {
      if (*ip && !server)
        server = start(gen, ip);
      portENTER_CRITICAL(&gate);
      if (gen == generation) {
        published = server ? session.info :
            (wm_access_t){.state = *ip ? WEB_ERROR : WEB_NO_WIFI};
        if (!server && *ip)
          generation++;
      }
      portEXIT_CRITICAL(&gate);
    }
    ulTaskNotifyTake(pdTRUE, (gen & 1u) ? pdMS_TO_TICKS(1000) : portMAX_DELAY);
  }
}
void wm_records_init(void) {
  if (xTaskCreate(monitor, "wm_web", 4608, NULL, 2, &supervisor) != pdPASS)
    published.state = WEB_ERROR;
}

wm_access_t wm_access(enum wm_action action) {
  bool wake = false;
  portENTER_CRITICAL(&gate);
  if (supervisor && action == ACCESS_ENABLE && !(generation & 1u)) {
    last_use = now();
    published = (wm_access_t){.state = WEB_STARTING};
    generation++;
    wake = true;
  } else if (action == ACCESS_DISABLE && (generation & 1u)) {
    generation++;
    published = (wm_access_t){.state = WEB_OFF};
    wake = true;
  }
  wm_access_t state = published;
  portEXIT_CRITICAL(&gate);
  if (wake)
    xTaskNotifyGive(supervisor);
  return state;
}
