#include "wm_metrics.h"
#include <assert.h>

int main(void) {
    wm_load_t f = {0};
    int16_t v[WM_AXES] = {112,22,405,7,0,42};
    f.feed=3500;
    wm_accumulate(&f,0,v);
    v[0]=51;
    v[1]=36;
    v[2]=107;
    f.feed=600;
    wm_accumulate(&f,499,v);
    assert(f.history[1].available==17 && f.history[1].feed[0]==3500 && f.history[1].feed[4]==600);
    assert(f.history[1].max10[0]==112 && f.history[1].max10[1]==36 &&
           f.history[1].max10[2]==405 && f.now10[2]==107 && f.now10[WM_C_CHANNEL]==42);
    wm_accumulate(&f,500,v);
    assert(f.history[2].slot==2 && f.history[2].max10[0]==51);
    wm_accumulate(&f,1500,v);
    assert(!f.history[3].slot && f.history[4].slot==4);
    wm_accumulate(&f,30000,v);
    assert(f.history[1].available==1 && f.history[1].feed[0]==600);
    assert(f.history[1].slot==61 && f.history[1].max10[0]==51);
}
