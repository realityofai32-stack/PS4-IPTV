/* SPDX-License-Identifier: GPL-3.0-or-later
 * Client callback cycle: blocking client -> core -> main native lifecycle.
 * No GL/SDK claimed on host. Verifies the actual production dispatcher.
 * (HW3's test, tests/v7-hwdec-player-3, with the two hook calls NG3 added: mpv may need the main thread while it
 * handles the answer, so they must not block it.)
 */
#define V7HW_CLIENT_IMPLEMENTATION
#include "../../src/player/hwdec/validated/client.h"
#include "../../src/player/hwdec/validated/runtime.h"
#include "../../src/player/hwdec/validated/actor.h"
#include "../../src/player/hwdec/broker.h"
#include <cassert>
#include <atomic>
#include <iostream>
#include <cstdlib>
#include <string>
#include "../../src/platform/log.h"
namespace diag {void writef(Level,const char*,const char*,...){};void flush(){}}   // flush: termination.cpp since NG13-FIX3
static hwi::Actor mainActor;static auto owner=std::this_thread::get_id();static std::thread::id clientOwner;static unsigned callbacks,updates,stops,hookAdds,hookAnswers;static uint64_t answered;static bool idle,nativeOwned;static unsigned released;
namespace v7hw {
void pump(){mainActor.pump();}
[[noreturn]]void fatal(const char*){abort();}
}
namespace hwdec {
struct Broker::Impl{};Broker::Broker():impl(new Impl){}Broker::~Broker()=default;Broker&Broker::get(){static Broker b;return b;}Status Broker::status()const{Status s;s.active=nativeOwned;return s;}
}
static void onClient(){assert(std::this_thread::get_id()!=owner);if(clientOwner==std::thread::id())clientOwner=std::this_thread::get_id();assert(clientOwner==std::this_thread::get_id());}
extern "C" {
mpv_handle*mpv_create(){onClient();return reinterpret_cast<mpv_handle*>(1);}
int mpv_initialize(mpv_handle*){onClient();return 0;}
void mpv_terminate_destroy(mpv_handle*){onClient();assert(idle && !nativeOwned);}
int mpv_set_option_string(mpv_handle*,const char*,const char*){onClient();return 0;}
int mpv_set_property_string(mpv_handle*,const char*,const char*){onClient();return 0;}
int mpv_set_property(mpv_handle*,const char*,mpv_format,void*){onClient();return 0;}
int mpv_get_property(mpv_handle*,const char*,mpv_format,void*v){onClient();*static_cast<int*>(v)=idle;return 0;}
char*mpv_get_property_string(mpv_handle*,const char*){onClient();return nullptr;}
int mpv_command(mpv_handle*,const char**){onClient();stops++;idle=true;return mainActor.call([&]{assert(std::this_thread::get_id()==owner);callbacks++;if(nativeOwned){released++;nativeOwned=false;}return 0;});}
int mpv_command_string(mpv_handle*,const char*){onClient();return mainActor.call([&]{assert(std::this_thread::get_id()==owner);callbacks++;return 17;});}
int mpv_observe_property(mpv_handle*,uint64_t,const char*,mpv_format){onClient();return 0;}
int mpv_request_log_messages(mpv_handle*,const char*){onClient();return 0;}
int mpv_hook_add(mpv_handle*,uint64_t u,const char*n,int p){onClient();assert(u==5 && p==50 && std::string(n)=="on_preloaded");hookAdds++;return 11;}
int mpv_hook_continue(mpv_handle*,uint64_t id){onClient();answered=id;hookAnswers++;return mainActor.call([&]{assert(std::this_thread::get_id()==owner);return 13;});}
mpv_event*mpv_wait_event(mpv_handle*,double t){if(t!=0)onClient();return nullptr;}
uint64_t mpv_render_context_update(mpv_render_context*){assert(std::this_thread::get_id()==owner);updates++;return 0;}
}
int main(){
 for(bool hardware:{false,true})for(bool active:{false,true}){
  idle=!active;nativeOwned=hardware && active;auto*h=v7hw::client_create();assert(h && v7hw::client_initialize(h)==0);auto*c=reinterpret_cast<mpv_render_context*>(2);v7hw::registerRender(c);
  for(int i=0;i<25;i++)assert(v7hw::client_command_string(h,"callback")==17);
  assert(v7hw::client_hook_add(h,5,"on_preloaded",50)==11);
  for(uint64_t id=1;id<=25;id++){assert(v7hw::client_hook_continue(h,id)==13);assert(answered==id);}
  v7hw::quiesce(h);assert(idle && !nativeOwned);v7hw::unregisterRender(c);v7hw::client_terminate_destroy(h);
 }
 assert(callbacks==104 && stops==4 && updates>=100 && released==1);
 assert(hookAdds==4 && hookAnswers==100);
 hwi::WorkerService w;assert(w.get());assert(w.get()->call([&]{return w.get()->call([]{return 7;});})==7);w.stop();
 v7hw::shutdownClientService();
 std::cout<<"PASS production client dispatcher: active/menu x HW on/off,104 nested owner callbacks,100 hook answers (each needs the owner) and 4 hooks on the client worker, idle/native release before render destruction; client worker joined\n";
}
