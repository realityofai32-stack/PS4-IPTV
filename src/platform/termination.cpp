// SPDX-License-Identifier: GPL-3.0-or-later
#include "termination.h"
#include "log.h"
#include "thread_id.h"
#include <csignal>
#include <atomic>
#include <cstdlib>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <dirent.h>
#ifdef __PS4__
#include <cstddef>
static_assert(sizeof(sigset_t)==16 && sizeof(struct sigaction)==32,"PS4/FreeBSD signal ABI");
static_assert(offsetof(struct sigaction,sa_flags)==8 && offsetof(struct sigaction,sa_mask)==12,"signal layout");
#endif
namespace exitflow {
namespace {
std::atomic<int> quitSignal{0};
static_assert(std::atomic<int>::is_always_lock_free,"signal flag must never acquire a lock");
thread_local volatile sig_atomic_t role=(int)Role::Other,stage=(int)Stage::Running;
int fds[2]={-1,-1};
unsigned traceNumber=0;
struct Record {uint32_t magic,kind,value,role,stage;};
static_assert(sizeof(Record)==20,"lifecycle file record ABI");
void record(uint32_t kind,uint32_t value){
 int saved=errno;Record r{0x56375832,kind,value,(uint32_t)role,(uint32_t)stage};
 for(int fd:fds)if(fd>=0){ // one small write per fd; no stdio/locks in handlers
  ssize_t unused=write(fd,&r,sizeof(r));(void)unused;
 }
 errno=saved;
}
void quitHandler(int sig){record(4,(uint32_t)sig);int expected=0;quitSignal.compare_exchange_strong(expected,sig,std::memory_order_relaxed);}
// What a crash leaves behind. Never memory contents (addresses of streams, names): only where in the program it was.
std::atomic<uint32_t> tracedThread{0};   // the thread whose stack is recorded: the first one that fails
std::atomic<bool> scanning{false};
uint32_t offsetOf(uintptr_t address){return (uint32_t)(address-(uintptr_t)&initialize);}   // the reader adds it back
[[maybe_unused]] void text(const char*s){
 struct {uint32_t magic;char part[16];} t{0x56375854,{}};
 static_assert(sizeof(t)==sizeof(Record),"one record size in the file");
 for(size_t done=0,n=strlen(s);done<n && done<160;done+=sizeof(t.part)){
  memset(t.part,0,sizeof(t.part));memcpy(t.part,s+done,n-done<sizeof(t.part)?n-done:sizeof(t.part));
  for(int fd:fds)if(fd>=0){ssize_t unused=write(fd,&t,sizeof(t));(void)unused;}
 }
}
// Everything on the stack that can be an address in the program (the reader keeps those behind a call). In a signal
// handler this includes the place that was interrupted: the system put it on the same stack.
__attribute__((noinline,no_sanitize("address"))) void traceStack(){
 uint32_t none=0;if(!tracedThread.compare_exchange_strong(none,threads::id()))return;
 record(12,threads::id());
 constexpr uintptr_t BELOW=8u<<20,ABOVE=40u<<20;
 const uintptr_t anchor=(uintptr_t)&initialize;
 const volatile uintptr_t*at=(const volatile uintptr_t*)__builtin_frame_address(0);
 scanning=true;   // the end of a thread's stack is not known: a fault there ends the scan (faultHandler)
 for(unsigned i=0,found=0;i<3072 && found<128;i++){
  const uintptr_t v=at[i];
  if(v+BELOW>anchor && v<anchor+ABOVE){record(13,offsetOf(v));found++;}
 }
 scanning=false;record(14,0);
}
void faultHandler(int sig){
 if(scanning && tracedThread==threads::id()){
  scanning=false;record(14,1);
  struct sigaction first{};first.sa_handler=SIG_DFL;sigemptyset(&first.sa_mask);
  sigaction(SIGABRT,&first,nullptr);sigaction(sig,&first,nullptr);
  kill(getpid(),SIGABRT);return;   // the scan is not the failure
 }
 record(5,(uint32_t)sig);traceStack();
 // Preserve crash semantics. Do not swallow a fault, jump out, or call _exit.
 struct sigaction original{};original.sa_handler=SIG_DFL;sigemptyset(&original.sa_mask);
 sigaction(sig,&original,nullptr);kill(getpid(),sig);
}
void atExit(){phase(Stage::AtExit);record(6,0);}
void unhandledException() noexcept {
    record(10, std::current_exception() ? 1u : 0u);
    std::abort();
}
}
const char*stageName(Stage s){
 static const char*names[]={"running","requested","save_progress","mpv_stop","mpv_idle","mpv_render_free","mpv_terminate_destroy","native_cleanup","stop_jobs","join_workers","graphics_teardown","system_service_exit","atexit","native_decode","native_drain","native_copy","native_reset","destroy_screens","destroy_application","stop_downloads","network_shutdown"};
 return (unsigned)s<sizeof(names)/sizeof(*names)?names[(unsigned)s]:"unknown";
}
void step(Step s){record(16,(uint32_t)s|threads::id()<<16);}
void threadRole(Role r){role=(int)r;}void phase(Stage s){stage=(int)s;}
void markCodecThread(){threadRole(Role::CodecWorker);}void markClientThread(){threadRole(Role::ClientWorker);}
unsigned runNumber(){return traceNumber;}
bool requested(){return quitSignal.load(std::memory_order_relaxed)!=0;}int requestedSignal(){return quitSignal.load(std::memory_order_relaxed);}
void boundary(Stage s,bool before){phase(s);record(before?2:3,(uint32_t)s);for(int fd:fds)if(fd>=0 && fsync(fd))LOG_W("lifecycle","lifecycle fsync failed errno%d",errno);LOG_I("lifecycle","HW3 %s %s",before?"BEFORE":"AFTER",stageName(s));diag::flush();   /* NG13-FIX3: the exit steps are in the file before the next one */if(!before)phase(Stage::Running);}
void context(uint32_t bits){
 static uint32_t last=UINT32_MAX;   // main thread only; a plain append survives the process being killed
 if(bits==last)return;
 last=bits;record(8,bits);
 LOG_I("lifecycle","context 0x%x: hardware setting %s, native modules %s, video player %s",(unsigned)bits,bits&HardwareSetting?"on":"off",bits&NativeModules?"loaded":"not loaded",bits&VideoPlayer?"open":"closed");
}
void auditAtExit(){std::atexit(atExit);}
void foreignGraphicsExit(){phase(Stage::FreeGraphics);record(7,0);}
void initialize(const std::string&dir,const std::string&build){
 threadRole(Role::Main);char name[160],path[640];
 // NG15: the build is in the name (only this build's traces are kept: platform/diag_retention.h). Nothing goes to a
 // USB drive by itself any more: the diagnostics ZIP takes the newest traces.
 const std::string tag=build.empty()?std::string("HW3"):build;
 for(unsigned n=1;n<100000;n++){
  snprintf(name,sizeof(name),"V7-Player-%s-lifecycle-run%06u.bin",tag.c_str(),n);snprintf(path,sizeof(path),"%s/%s",dir.c_str(),name);
  fds[0]=open(path,O_WRONLY|O_CREAT|O_EXCL|O_APPEND,0600);if(fds[0]>=0)traceNumber=n;if(fds[0]>=0 || errno!=EEXIST)break;
 }
 record(1,0);
 std::set_terminate(unhandledException);
 struct sigaction action{};sigemptyset(&action.sa_mask);action.sa_flags=0;
 // These numbers agree between FreeBSD/PS4 and POSIX hosts. Leave thread-library
 // signals and uncatchable SIGKILL alone. No blanket all-signals handler.
 action.sa_handler=quitHandler;
 for(int sig:{SIGHUP,SIGINT,SIGQUIT,SIGTERM})if(sigaction(sig,&action,nullptr)){record(9,(uint32_t)sig);LOG_W("lifecycle","termination handler signal%d failed errno%d",sig,errno);}
 action.sa_handler=faultHandler;
#ifdef __PS4__
 // musl's bits/signal.h still contains Linux SIGBUS/SIGSYS numbers. Native PS4
 // uses FreeBSD10/12; install by native number, not those two incorrect macros.
 const int fatal[]={4,5,6,8,10,11,12,13};
#else
 const int fatal[]={SIGILL,SIGTRAP,SIGABRT,SIGFPE,SIGBUS,SIGSEGV,SIGSYS,SIGPIPE};
#endif
 for(int sig:fatal)if(sigaction(sig,&action,nullptr)){record(9,(uint32_t)sig);LOG_W("lifecycle","fault breadcrumb signal%d unavailable errno%d",sig,errno);}
 LOG_I("lifecycle","HW3 signal handlers installed: quit requests deferred to main; faults re-raised; trace internal=%d",fds[0]>=0);
}
}

#if defined(__PS4__) || defined(V7_CRASH_HOOKS)
// The program is linked with --wrap=abort: every abort() of every linked library comes here first (mpv and FFmpeg, the
// C++ runtime, failed assertions). It is then done as before.
extern "C" {
[[noreturn]] void __real_abort(void);
[[noreturn]] void __wrap_abort(void);
void __wrap_abort(void){
 exitflow::record(11,exitflow::offsetOf((uintptr_t)__builtin_return_address(0)));exitflow::traceStack();
 __real_abort();
}
#ifdef __PS4__
// Instead of the SDK's, whose message goes to a stream that nobody can read on a console.
[[noreturn]] void __assert_fail(const char*expression,const char*file,int line,const char*function);
void __assert_fail(const char*expression,const char*file,int line,const char*function){
#else
[[noreturn]] void v7_assert_fail(const char*expression,const char*file,int line,const char*function);
void v7_assert_fail(const char*expression,const char*file,int line,const char*function){
#endif
 exitflow::record(15,(uint32_t)line);
 const char*name=file?strrchr(file,'/'):nullptr;   // never a folder of the PC that built it
 exitflow::text(name?name+1:file?file:"?");exitflow::text(function?function:"?");exitflow::text(expression?expression:"?");
 __wrap_abort();
}
}
#endif
