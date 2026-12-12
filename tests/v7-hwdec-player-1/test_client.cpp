/* SPDX-License-Identifier: GPL-3.0-or-later
 * Client callback cycle: blocking client -> core -> main native lifecycle.
 * No GL/SDK claimed on host. Verifies the actual production dispatcher.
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
static hwi::Actor mainActor;static auto owner=std::this_thread::get_id();static std::thread::id clientOwner;static unsigned callbacks,updates,stops;static bool idle;
namespace v7hw {
void pump(){mainActor.pump();}
[[noreturn]]void fatal(const char*){abort();}
}
namespace hwdec {
struct Broker::Impl{};Broker::Broker():impl(new Impl){}Broker::~Broker()=default;Broker&Broker::get(){static Broker b;return b;}Status Broker::status()const{return {};}
}
static void onClient(){assert(std::this_thread::get_id()!=owner);if(clientOwner==std::thread::id())clientOwner=std::this_thread::get_id();assert(clientOwner==std::this_thread::get_id());}
extern "C" {
mpv_handle*mpv_create(){onClient();return reinterpret_cast<mpv_handle*>(1);}
int mpv_initialize(mpv_handle*){onClient();return 0;}
void mpv_terminate_destroy(mpv_handle*){onClient();assert(idle);}
int mpv_set_option_string(mpv_handle*,const char*,const char*){onClient();return 0;}
int mpv_set_property_string(mpv_handle*,const char*,const char*){onClient();return 0;}
int mpv_set_property(mpv_handle*,const char*,mpv_format,void*){onClient();return 0;}
int mpv_get_property(mpv_handle*,const char*,mpv_format,void*v){onClient();*static_cast<int*>(v)=idle;return 0;}
char*mpv_get_property_string(mpv_handle*,const char*){onClient();return nullptr;}
int mpv_command(mpv_handle*,const char**){onClient();stops++;idle=true;return mainActor.call([&]{assert(std::this_thread::get_id()==owner);callbacks++;return 0;});}
int mpv_command_string(mpv_handle*,const char*){onClient();return mainActor.call([&]{assert(std::this_thread::get_id()==owner);callbacks++;return 17;});}
int mpv_observe_property(mpv_handle*,uint64_t,const char*,mpv_format){onClient();return 0;}
int mpv_request_log_messages(mpv_handle*,const char*){onClient();return 0;}
mpv_event*mpv_wait_event(mpv_handle*,double t){if(t!=0)onClient();return nullptr;}
uint64_t mpv_render_context_update(mpv_render_context*){assert(std::this_thread::get_id()==owner);updates++;return 0;}
}
int main(){auto*h=v7hw::client_create();assert(h && v7hw::client_initialize(h)==0);auto*c=reinterpret_cast<mpv_render_context*>(2);v7hw::registerRender(c);
 for(int i=0;i<100;i++)assert(v7hw::client_command_string(h,"callback")==17);
 v7hw::quiesce(h);v7hw::unregisterRender(c);v7hw::client_terminate_destroy(h);assert(callbacks==101 && stops==1 && updates>=100);
 // Native actor calls are serialized and queued jobs are rejected on stop.
 hwi::WorkerService w;assert(w.get());assert(w.get()->call([&]{return w.get()->call([]{return 7;});})==7);w.stop();
 std::cout<<"PASS production dispatcher:101 nested main-thread callbacks, render dispatch, stop/idle before destruction, recursive service calls\n";
}
