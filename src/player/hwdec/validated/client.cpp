/* SPDX-License-Identifier: GPL-3.0-or-later */
#define V7HW_CLIENT_IMPLEMENTATION
#include "client.h"
#include "runtime.h"
#include "../../../platform/clock.h"
#include "../../../platform/termination.h"
#include "actor.h"
#include "../broker.h"
#include <algorithm>
#include <vector>
#include <chrono>
#include <thread>
namespace v7hw {
// Limits are wall-clock seconds: std::chrono::steady_clock counts processor time on the PS4 (clock.h).
static double now(){return clockx::monotonic();}
static std::thread::id owner;static std::vector<mpv_render_context*>renders;
// The service is process-lifetime. Shutdown quiesces clients before freeing GL.
static hwi::WorkerService&service(){static auto*s=new hwi::WorkerService(exitflow::markClientThread);return *s;}
static void waitMain(){pump();for(auto*c:renders)mpv_render_context_update(c);}
static int call(std::function<int()>fn){
 if(!service().get())return MPV_ERROR_NOMEM;
 double begin=now();bool main=std::this_thread::get_id()==owner;
 return service().get()->call(std::move(fn),main?std::function<void()>([&]{waitMain();if(now()-begin>90)fatal("libmpv client did not quiesce within90s; no SDK cancellation attempted");}):std::function<void()>{});
}
void shutdownClientService(){if(!renders.empty())fatal("render contexts still registered when joining client service");service().stop();}
void registerRender(mpv_render_context*c){renders.push_back(c);}
void unregisterRender(mpv_render_context*c){renders.erase(std::remove(renders.begin(),renders.end(),c),renders.end());}
mpv_handle*client_create(){// V7's first player is constructed on the GL owner.
 if(owner==std::thread::id())owner=std::this_thread::get_id();
 mpv_handle*out=nullptr;call([&]{out=mpv_create();return out?0:MPV_ERROR_NOMEM;});return out;
}
int client_initialize(mpv_handle*h){return call([&]{return mpv_initialize(h);});}
void client_terminate_destroy(mpv_handle*h){call([&]{mpv_terminate_destroy(h);return 0;});}
int client_set_option_string(mpv_handle*h,const char*n,const char*v){return call([&]{return mpv_set_option_string(h,n,v);});}
int client_set_property_string(mpv_handle*h,const char*n,const char*v){return call([&]{return mpv_set_property_string(h,n,v);});}
int client_set_property(mpv_handle*h,const char*n,mpv_format f,void*v){return call([&]{return mpv_set_property(h,n,f,v);});}
int client_get_property(mpv_handle*h,const char*n,mpv_format f,void*v){return call([&]{return mpv_get_property(h,n,f,v);});}
char*client_get_property_string(mpv_handle*h,const char*n){char*out=nullptr;call([&]{out=mpv_get_property_string(h,n);return 0;});return out;}
int client_command(mpv_handle*h,const char**a){return call([&]{return mpv_command(h,a);});}
int client_command_string(mpv_handle*h,const char*s){return call([&]{return mpv_command_string(h,s);});}
int client_observe_property(mpv_handle*h,uint64_t u,const char*n,mpv_format f){return call([&]{return mpv_observe_property(h,u,n,f);});}
int client_request_log_messages(mpv_handle*h,const char*s){return call([&]{return mpv_request_log_messages(h,s);});}
mpv_event*client_wait_event(mpv_handle*h,double t){if(t==0)return mpv_wait_event(h,0);mpv_event*out=nullptr;call([&]{out=mpv_wait_event(h,t);return 0;});return out;}
int client_hook_add(mpv_handle*h,uint64_t u,const char*n,int p){return call([&]{return mpv_hook_add(h,u,n,p);});}
int client_hook_continue(mpv_handle*h,uint64_t id){return call([&]{return mpv_hook_continue(h,id);});}
void quiesce(mpv_handle*h){
 exitflow::boundary(exitflow::Stage::MpvIdle,true);
 int stopped=call([&]{const char*args[]={"stop",nullptr};return mpv_command(h,args);});
 if(stopped<0)fatal("mpv stop rejected before render shutdown");
 const double start=now();
 while(true){int idle=0;client_get_property(h,"idle-active",MPV_FORMAT_FLAG,&idle);
  if(idle && !hwdec::Broker::get().status().active)break;
  if(now()-start>5)fatal("mpv/native session not idle after stop; resources retained");
  client_wait_event(h,0);waitMain();std::this_thread::sleep_for(std::chrono::milliseconds(1));
 }
 exitflow::boundary(exitflow::Stage::MpvIdle,false);
}
}
