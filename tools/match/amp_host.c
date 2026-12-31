/* amp in.f32 out.f32 model gain master tone level */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fx.h"
#include "amp_sim.c"
#include "tests/still.h"
int cold_code_ready(void){return 1;} int sdram_ok(void){return 1;} void *sdram_alloc(size_t n){return calloc(1,n);}
int main(int c,char**v){ (void)c; FILE*f=fopen(v[1],"rb"),*o=fopen(v[2],"wb"); fx_block_t b; memset(&b,0,sizeof b); b.model=(uint8_t)atoi(v[3]);
 for(int i=0;i<4;i++) b.p[i]=(uint8_t)atoi(v[4+i]); amp_sim_init(); float l[DSP_MAX_BLOCK_SIZE],r[DSP_MAX_BLOCK_SIZE];
 while(fread(l,4,DSP_BLOCK_SIZE,f)==DSP_BLOCK_SIZE){memcpy(r,l,sizeof l);amp_sim_process(0,l,r,still(&b));fwrite(l,4,DSP_BLOCK_SIZE,o);} return 0;}
