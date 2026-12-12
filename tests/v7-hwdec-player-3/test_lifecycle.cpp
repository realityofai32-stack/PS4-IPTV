// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../src/platform/termination.h"
#include "../../src/platform/log.h"
#include "../../src/app/shutdown_screens.h"
#include <cassert>
#include <csignal>
#include <thread>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <fstream>
#include <filesystem>
#include <iostream>
#include <exception>
namespace diag {void writef(Level,const char*,const char*,...){};void flush(){}}   // flush: termination.cpp since NG13-FIX3
struct Screen {bool&alive;int&destroyed;~Screen(){assert(alive);destroyed++;}};
int main(){
 // App's actual collector: active player/menu x HW enabled/disabled. Screen
 // destructors must execute BEFORE services/stores go out of lifetime.
 {bool servicesAlive=true;int destroyed=0;auto*a=new Screen{servicesAlive,destroyed};auto*b=new Screen{servicesAlive,destroyed};auto*c=new Screen{servicesAlive,destroyed};
  std::vector<Screen*>stack{a},graveyard{b};std::vector<std::pair<int,Screen*>>pending{{0,c},{0,a}};
  for(auto*p:appshutdown::takeScreens(stack,graveyard,pending))delete p;
  servicesAlive=false;assert(destroyed==3 && stack.empty() && graveyard.empty() && pending.empty());
 }
 char pattern[]="/tmp/v7-hw2-exit-XXXXXX";char*base=mkdtemp(pattern);assert(base);
 for(int sig:{SIGHUP,SIGINT,SIGQUIT,SIGTERM,SIGABRT}){
  auto dir=std::string(base)+"/"+std::to_string(sig);std::filesystem::create_directory(dir);pid_t child=fork();assert(child>=0);
  if(child==0){struct rlimit limit{0,0};setrlimit(RLIMIT_CORE,&limit);exitflow::initialize(dir);exitflow::auditAtExit();
   if(sig==SIGABRT){raise(sig);_exit(99);}
   std::thread codec([&]{exitflow::markCodecThread();exitflow::phase(exitflow::Stage::NativeDecode);raise(sig);});codec.join();
   assert(exitflow::requested() && exitflow::requestedSignal()==sig);exitflow::boundary(exitflow::Stage::StopMpv,true);exitflow::boundary(exitflow::Stage::StopMpv,false);_exit(0);
  }
  int status;assert(waitpid(child,&status,0)==child);if(sig==SIGABRT)assert(WIFSIGNALED(status) && WTERMSIG(status)==SIGABRT);else assert(WIFEXITED(status) && WEXITSTATUS(status)==0);
  std::ifstream file(dir+"/V7-Player-HW3-lifecycle-run000001.bin",std::ios::binary);uint32_t row[5];bool found=false;
  while(file.read((char*)row,sizeof(row))){assert(row[0]==0x56375832);if(row[1]==(sig==SIGABRT?5u:4u) && row[2]==(unsigned)sig){found=true;if(sig!=SIGABRT)assert(row[3]==(unsigned)exitflow::Role::CodecWorker && row[4]==(unsigned)exitflow::Stage::NativeDecode);}}
  assert(found);
 }
 {
  auto dir=std::string(base)+"/terminate";std::filesystem::create_directory(dir);
  pid_t child=fork();assert(child>=0);
  if(child==0){
   struct rlimit limit{0,0};setrlimit(RLIMIT_CORE,&limit);exitflow::initialize(dir);
   std::thread worker([]{try{throw 42;}catch(...){std::terminate();}});worker.join();_exit(99);
  }
  int status;assert(waitpid(child,&status,0)==child && WIFSIGNALED(status) && WTERMSIG(status)==SIGABRT);
  std::ifstream file(dir+"/V7-Player-HW3-lifecycle-run000001.bin",std::ios::binary);
  uint32_t row[5];bool marked=false,aborted=false;
  while(file.read((char*)row,sizeof(row))){
   if(row[1]==10){assert(row[2]==1 && row[3]==(unsigned)exitflow::Role::Other);marked=true;}
   if(row[1]==5){assert(marked && row[2]==SIGABRT);aborted=true;}
  }
  assert(aborted);
 }
 std::cout<<"PASS screen/service lifetime order,4 deferred close signals from worker thread, persistent role/stage records; SIGABRT re-raised, not hidden\n";
}
