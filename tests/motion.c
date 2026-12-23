/* Production decoder, live map and writer. Use a fresh temporary directory. */
#include "edge.h"
#include "../components/app_metrics/history.c"
#include <assert.h>

static edge_t edge;
static unsigned now;
static int sample(int tool, int state, int rpm, int feed, int line, const char *nc,
                  const char *previous, int x, int b, int c, int work, bool gap) {
  static char json[2048];
  int n = snprintf(json, sizeof json,
      "{\"action\":\"RealTimeDataRes\",\"data\":{\"mode\":7,\"status\":%d,"
      "\"load\":[0,0,0,0,0,0,0],\"feed\":%d,\"spindleSpeed\":%d,"
      "\"spindleTemp\":21,\"MCS\":[%.3f,0,0,0,%d,%.3f],"
      "\"WCS\":[%d,0,0,0,0,0],\"csType\":1,"
      "\"program\":{\"curLine\":%d,\"name\":\"part.nc\",\"curProgram\":\"%s\","
      "\"currentLines\":{\"startLine\":1,\"lines\":[\"%s\",\"%s\"]},"
      "\"totalLine\":200,\"isFinish\":%d},\"toolInfo\":{\"toolNo\":%d},"
      "\"originOffset\":{\"index\":\"G54\",\"offset\":[0,0,0,0,0,0]},"
      "\"feedRate\":100,\"spindleRate\":100}}",
      state,feed,rpm,x/1000.,b,c/1000.,work,line,nc,previous,nc,!line,tool);
  assert(n>0 && (size_t)n<sizeof json);
  now += 100;
  int len=edge_push(&edge,json,now,gap);
  assert(len>=0);
  return len;
}
static void nc(const char *block, const char *prior, int speed, bool plot) {
  sample(4,1,speed,120,2,block,prior,100,0,0,2,false);
  assert(edge.now.map_point==plot && !edge.now.machine);
}
static void save(void) {
  snapshot_t *s=&edge.now;
  wm_observation_t v={.ms=now,.frame=s->map_frame,.op_line=s->op_line,
    .tool=s->tool,.line=s->line,.rpm=s->rpm,.feed=s->feed,.state=s->status,
    .finished=s->finished,.plot=s->map_point,.machine=s->machine};
  memcpy(v.program,s->program,sizeof v.program);
  memcpy(v.operation,s->operation,sizeof v.operation);
  memcpy(v.pos,s->pos,sizeof v.pos);
  assert(wm_history_enqueue(&v));
  if(s->map_point) {
    if(s->machine)
      wm_map_machine(now,s->map_frame,s->tool,s->pos,s->feed,0,true);
    else
      wm_map_add(now,s->map_frame,s->tool,s->pos+6,s->feed,0,true);
  }
}
static void write_row(FILE *file, record_t *row) {
  row->crc=checksum(row);
  assert(fwrite(row,sizeof *row,1,file)==1);
}
/* An old file can span multiple 4096-point pages of F0 motion. Check that
 * seeking to page two retains the first changed sample and ignores gaps. */
static void legacy_pages(void) {
  char path[150];
  path_for(path,2);
  FILE *file=fopen(path,"wbx");
  assert(file);
  record_t row={.tag=HEAD,.head={.id=2}};
  write_row(file,&row);
  row=(record_t){.tag=FRAME};
  for(unsigned i=0;i<=PAGE+4;i++) {
    row.sample.mcs[0]=i;
    row.sample.flags=i==2 ? GAP : 0;
    write_row(file,&row);
  }
  row=(record_t){.tag=END,.end={.samples=PAGE+5}};
  write_row(file,&row);
  assert(!fclose(file));
  assert(load_index(2) && a.read.inferred && a.read.count==1);
  a.section=0;
  assert(load_page(0) && a.ui.total==PAGE+3 && a.ui.shown==PAGE);
  assert(load_page(2) && a.ui.machine && a.ui.shown==3);
  assert(a.view[0].dot.xyz[0]==PAGE+2 && a.view[2].dot.xyz[0]==PAGE+4);
  assert(load_page(1) && a.ui.shown==PAGE);
  assert(a.view[0].dot.xyz[0]==1 && a.view[1].dot.xyz[0]==3);
}
static void replay(const char *dir) {
  assert(wm_history_mount(dir,128u<<20));
  assert(load_index(9) && a.read.inferred && a.read.count==1);
  a.section=0;
  assert(load_page(0) && a.ui.machine && a.ui.shown==413);
  assert(a.read.sec[0].tool==33 && a.view[0].dot.xyz[0]==0);
  assert(a.view[0].dot.xyz[2]==336 && a.view[0].dot.feed==1949);
  wm_history_stop();
  puts("PASS local #09, 413 inferred T33 MCS points");
}
int main(int argc, char **argv) {
  assert(argc==2 || argc==3);
  assert(wm_map_init() && wm_history_mount(argv[1],128u<<20));
  nc("G1 X1.0","",0,true);
  nc("N20 g02 X1 Y1 I1","",0,true);
  nc("X1","G1 X0",0,true);
  nc("G76 Z-1 R1","G0 X10",0,true);
  nc("G01 X1","",12000,true);
  nc("N2 G00 X1","",0,false);
  nc("X1","G0 X0",0,false);
  nc("G53 G1 X2","",0,false);
  nc("M654 T1","",0,false);
  nc("T2 M06","",0,false);
  nc("N20 M09 (X1)","G1 X0",0,false);
  nc("(1001)","",0,false);
  nc("G1 X1","",-1,false);
  sample(1,1,0,0,2,"G1 X1","",0,0,0,0,false);
  assert(!edge.now.map_point);
  sample(1,1,0,300,0,"%","",0,0,0,0,false);
  assert(!edge.now.map_point);
  assert(wm_record_begin(now));
  sample(0,0,0,0,0,"","",0,0,0,81,true);
  assert(!edge.now.map_point); save();
  sample(0,0,0,0,0,"","",0,5,0,85,false);
  assert(!edge.now.map_point); save(); /* WCS edit and unused B slot */
  assert(sample(0,0,0,0,0,"","",1,5,0,85,false)>0);
  assert(edge.now.machine && edge.now.map_point && edge.moving && edge.boost);
  assert(edge.frame[8]&16); save();
  sample(0,0,0,0,0,"","",1,5,0,85,false);
  assert(!edge.now.map_point && edge.boost); save();
  sample(0,0,0,0,0,"","",1,5,1,85,false);
  assert(edge.now.machine); save(); /* C rotary only */
  sample(0,0,0,0,0,"","",200,5,1,85,true);
  assert(!edge.now.map_point); save();
  sample(3,0,0,0,0,"","",300,5,1,85,false);
  assert(!edge.now.map_point); save();
  assert(edge_push(&edge,"{}",now+5,false)<0);
  sample(3,0,0,0,0,"","",310,5,1,85,false);
  assert(!edge.now.map_point); save();
  sample(3,0,7000,0,0,"","",311,5,1,85,false);
  assert(edge.now.machine); save();
  sample(33,1,0,60,0,"%","",410,5,1,85,false);
  assert(edge.now.machine && edge.now.finished && !edge.now.program[0]); save();
  sample(33,1,0,300,0,"%","",445,5,1,85,false); save();
  nc("G01 X2","",0,true); save();
  assert(wm_record_end(now));wm_history_pump(now+400);
  assert(wm_record_snapshot().state==REC_SAVED);
  assert(load_index(1) && !a.read.inferred && a.read.count==4);
  assert(a.read.header.head.features&CLASSIFIED);
  wm_dot_t p[6];
  assert(wm_map_copy(1,6,p) && !wm_map_span(0).machine);
  assert(wm_map_span(1).machine && wm_map_span(1).tool==0);
  assert(p[0].feed==0 && p[0].xyz[0]==1 && p[2].xyz[0]==311);
  assert(p[3].xyz[0]==410 && p[5].xyz[0]==2000 && p[5].feed==120);
  unsigned first=0;
  for(a.section=0;a.section<4;a.section++) {
    assert(load_page(0) && a.ui.machine==(a.section<3));
    for(unsigned i=0;i<a.ui.shown;i++,first++)
      assert(first<6 && !memcmp(&a.view[i].dot,&p[first],sizeof p[0]));
  }
  assert(first==6);
  legacy_pages();
  wm_history_stop();
  wm_map_free();
  puts("PASS stationary NC, exclusions, F0 / T0, gaps, MCS-only movement, live vs archive");
  if(argc==3)replay(argv[2]);
}
