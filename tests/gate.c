#include <assert.h>
#include <string.h>
#define N 1600
#include "gate.h"
static gate_t g;
static void block(int x) {
    int16_t buf[2*N]={0};
    for(int i=0;i<N;i++)buf[i*2]=i%2?x:-x;
    push_audio(&g,buf,(g.count+1)*100000LL);
}
int main(void){
    for(int i=0;i<25;i++)block(100);
    block(5000);
    assert(!g.events);
    block(5000);
    assert(g.events==1&&g.saved==21&&g.start_us==600000);
    for(int i=0;i<35;i++)block(100);
    assert(g.saved==51&&g.clip[19][0]==-5000&&g.clip[20][0]==-5000&&g.clip[50][0]==-100);
}
