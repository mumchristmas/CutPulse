#include "discovery.h"
#include "edge.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static int snapshot(edge_t *edge, unsigned t, const char *load) {
  char json[500];
  snprintf(json, sizeof json,
           "{\"action\":\"RealTimeDataRes\",\"data\":{\"load\":[%s],\"mode\":0,"
           "\"feed\":0,\"status\":0,\"spindleSpeed\":0,\"spindleTemp\":25,"
           "\"MCS\":[0,0,0,0,0,0],\"WCS\":[0,0,0,0,0,0],"
           "\"program\":{\"name\":\"test\",\"isFinish\":0,\"curLine\":0,"
           "\"totalLine\":0},"
           "\"toolInfo\":{\"toolNo\":1},\"originOffset\":{},\"io\":{},"
           "\"spindleRate\":100,\"feedRate\":100,\"csType\":0}}",
           load);
  return edge_push(edge, json, t, 0);
}
int main(void) {
  wm_nearby_t near = {.local = {192, 0, 2, 95}, .mask = {255, 255, 255, 0}};
  const uint8_t a[] = {192, 0, 2, 31}, b[] = {192, 0, 2, 32},
                wrong[] = {192, 0, 3, 31};
  const char *reply = "{\"Interface\":\"wlan0\",\"Ip\":\"192.0.2.31\",\"Sn\":"
                      "\"SAMPLE_1234\",\"SysVer\":\"1.2.1\"}";
  const char *legacy = "{\"Wlan0Ip\":\"192.0.2.32\",\"Sn\":\"OTHER_1234\"}";
  assert(strlen(WM_DISCOVER) == 22 && !wm_pick(&near, ""));
  assert(!wm_offer(&near, a, "{") && !wm_offer(&near, b, reply));
  assert(!wm_offer(&near, wrong,
                   "{\"Ip\":\"192.0.3.31\",\"Sn\":\"SAMPLE_1234\"}"));
  assert(wm_offer(&near, a, reply) && wm_pick(&near, "") == near.peers);
  assert(!wm_offer(&near, a, reply) && near.count == 1);
  assert(!wm_pick(&near, "OTHER_1234"));
  assert(wm_offer(&near, b, legacy) && !wm_pick(&near, ""));
  assert(wm_pick(&near, "OTHER_1234") == near.peers + 1);
  assert(!wm_offer(&near, b, "{\"Ip\":\"192.0.2.32\",\"Sn\":\"CLASH_1234\"}") &&
         !wm_pick(&near, "OTHER_1234"));
  const char *info = "{\"action\":\"GetMachineInfoRes\",\"data\":{\"system\":{"
                     "\"Sn\":\"SAMPLE_1234\"}}}";
  char sn[WM_SN_MAX + 1] = {0};
  assert(!wm_identify(reply, "", sn) && !wm_identify(info, "OTHER_1234", sn));
  assert(wm_identify(info, "SAMPLE_1234", sn) && !strcmp(sn, "SAMPLE_1234"));
  assert(!wm_identify("{\"action\":\"GetMachineInfoRes\",\"code\":1,\"data\":{"
                      "\"system\":{\"Sn\":\"SAMPLE_1234\"}}}",
                      "", sn));
  edge_t edge = {0};
  assert(snapshot(&edge, 0, "1,2,3,4,5,99,6.1") > 0);
  assert(edge.now.load[WM_C_CHANNEL] == 61 && sizeof edge.now.load == 12);
  assert(snapshot(&edge, 100, "1,2,3,4,5,0,6.1") == 0);
  assert(snapshot(&edge, 200, "1,2,3,4,5,null,6.1") == 0);
  assert(snapshot(&edge, 300, "1,2,3,4,5,99,6.2") == 27 &&
         edge.now.load[5] == 62);
  assert(snapshot(&edge, 400, "1,2,3,4,5,99") == -1);
  puts("PASS LAN validation, deduplication, serial binding, ambiguous replies, "
       "B ignored, C retained");
}
