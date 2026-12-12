#include "integration_policy.h"
#include <assert.h>
#include <limits.h>
int main(void){
 IpStream s={.codec=1,.profile=100,.level=41,.width=1920,.height=1080,.fps=24,.refs=4,.depth=8,.progressive=1,.chroma=1,.color_matrix=1,.transfer=1,.primaries=1};IpEvidence e={.stream=s,.firmware=1302,.pro=0,.pixel_correct=1,.native_decoded=1,.renderer_correct=1,.clean_shutdown=1,.sessions=3,.renderer_backend=IP_RENDERER_PIGLET_CPU,.integration_validated=1,.frames=1440,.elapsed_us=28000000};
 assert(ip_select(0,&s,1302,0,IP_RENDERER_PIGLET_CPU,&e,1)==IP_SOFTWARE);assert(ip_select(1,&s,1302,0,IP_RENDERER_PIGLET_CPU,&e,1)==IP_HARDWARE);
 assert(ip_select(1,&s,1303,0,IP_RENDERER_PIGLET_CPU,&e,1)==IP_SOFTWARE);assert(ip_select(1,&s,1302,1,IP_RENDERER_PIGLET_CPU,&e,1)==IP_SOFTWARE);
 for(unsigned i=0;i<4;i++){IpEvidence q=e;if(i==0)q.native_decoded=0;if(i==1)q.pixel_correct=0;if(i==2)q.renderer_correct=0;if(i==3)q.clean_shutdown=0;assert(ip_select(1,&s,1302,0,IP_RENDERER_PIGLET_CPU,&q,1)==IP_SOFTWARE);}
 IpStream bad=s;bad.depth=10;assert(ip_select(1,&bad,1302,0,IP_RENDERER_PIGLET_CPU,&e,1)==IP_SOFTWARE);bad=s;bad.codec=974921;assert(ip_select(1,&bad,1302,0,IP_RENDERER_PIGLET_CPU,&e,1)==IP_SOFTWARE);bad=s;bad.refs=8;assert(ip_select(1,&bad,1302,0,IP_RENDERER_PIGLET_CPU,&e,1)==IP_SOFTWARE);bad=s;bad.progressive=0;assert(ip_select(1,&bad,1302,0,IP_RENDERER_PIGLET_CPU,&e,1)==IP_SOFTWARE);
 IpEvidence q=e;q.elapsed_us=60000000;assert(ip_select(1,&s,1302,0,IP_RENDERER_PIGLET_CPU,&q,1)==IP_SOFTWARE);q=e;q.frames=UINT64_MAX;assert(ip_select(1,&s,1302,0,IP_RENDERER_PIGLET_CPU,&q,1)==IP_SOFTWARE);
 IpState state;ip_start(&state,1);ip_native_failure(&state,1,1);assert(state.decoder==IP_WAIT_IDR && !state.release_gpu_after_fence && !state.retain_packet);ip_keyframe(&state);assert(state.decoder==IP_SOFTWARE && state.retain_packet);unsigned epoch=state.clock_epoch;ip_discontinuity(&state);assert(state.clock_epoch==epoch+1);ip_keyframe(&state);assert(state.decoder==IP_SOFTWARE);
 int64_t prev=INT64_MIN;assert(ip_pts33((UINT64_C(1)<<33)-100,&prev)==(INT64_C(1)<<33)-100);assert(ip_pts33(50,&prev)==(INT64_C(1)<<33)+50);assert(ip_pts33(25,&prev)==(INT64_C(1)<<33)+25);
 prev=INT64_MAX;assert(ip_pts33(0,&prev)==0);bad=s;bad.fps=UINT_MAX;assert(ip_select(1,&bad,1302,0,IP_RENDERER_PIGLET_CPU,&e,1)==IP_SOFTWARE);
 q=e;q.integration_validated=0;assert(ip_select(1,&s,1302,0,IP_RENDERER_PIGLET_CPU,&q,1)==IP_SOFTWARE);q=e;q.renderer_backend=IP_RENDERER_OPENGNM;assert(ip_select(1,&s,1302,0,IP_RENDERER_PIGLET_CPU,&q,1)==IP_SOFTWARE);
 return 0;
}
