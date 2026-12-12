#include "cpu_transfer.h"
#include <stdlib.h>
#include <string.h>
#include <assert.h>
static unsigned channel(int x){x=(x+128)>>8;return x<0?0:x>255?255:(unsigned)x;}
int main(void){
 unsigned char *a,*b;assert(!posix_memalign((void**)&a,64,65536));assert(!posix_memalign((void**)&b,64,65536));
 for(unsigned i=0;i<65536;i++)a[i]=(unsigned char)(i*47+i/3);
 for(unsigned n=1;n<4096;n++){assert(!cpu_stage_nv12(b,a,n,0));assert(!memcmp(a,b,n));assert(!cpu_stage_nv12(b,a,n,1));assert(!memcmp(a,b,n));}
 assert(cpu_stage_nv12(b,a+1,16,1));
 for(unsigned w=2;w<=130;w+=2){unsigned h=10,pitch=(w+15)&~15u,rows=16;CpuNv12Layout l={w,h,pitch,0,pitch*rows};
  unsigned char rgb[130*10*4];assert(!cpu_nv12_rgba(rgb,sizeof(rgb),a,65536,&l));
  for(unsigned y=0;y<h;y++)for(unsigned x=0;x<w;x++){int Y=a[y*pitch+x]-16,U=a[l.visible_uv_offset+(y/2)*pitch+(x/2)*2]-128,V=a[l.visible_uv_offset+(y/2)*pitch+(x/2)*2+1]-128;unsigned char*o=rgb+(y*w+x)*4;
   assert(o[0]==channel(298*Y+459*V));assert(o[1]==channel(298*Y-55*U-136*V));assert(o[2]==channel(298*Y+541*U));assert(o[3]==255);
  }
  assert(cpu_nv12_rgba(rgb,1,a,65536,&l));assert(cpu_nv12_rgba(rgb,sizeof(rgb),a,1,&l));
 }
 free(a);free(b);return 0;
}
