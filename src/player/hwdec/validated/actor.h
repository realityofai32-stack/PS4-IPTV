/* SPDX-License-Identifier: GPL-3.0-or-later
 * mpv/FFmpeg clients post work; MAIN executes initialization and destruction.
 * A dedicated codec actor can execute Decode/Flush/Reset and NV12 reads. No client stack/pointer is abandoned while an SDK call runs.
 * Pump outside mpv render calls. Never wait for a libmpv client from the owner.
 */
#pragma once
#include <condition_variable>
#include <functional>
#include <mutex>
#include <deque>
#include <memory>
#include <thread>
#include <atomic>
#include <chrono>
namespace hwi {
class Actor {
 struct Job {std::function<int()>fn;bool done{};int result{-1};std::condition_variable cv;};
 std::thread::id owner{std::this_thread::get_id()};std::mutex m;std::deque<std::shared_ptr<Job>>jobs;std::condition_variable available;bool closed{};
 public:
 std::thread::id ownerId()const{return owner;}
 int call(std::function<int()>fn, std::function<void()>waitPump={}){
  if(std::this_thread::get_id()==owner)return fn();
  auto j=std::make_shared<Job>();j->fn=std::move(fn);std::unique_lock<std::mutex>l(m);if(closed || jobs.size()>=16)return -1;jobs.push_back(j);available.notify_one();
  while(!j->done){
   if(!waitPump){j->cv.wait(l,[&]{return j->done;});break;}
   j->cv.wait_for(l,std::chrono::milliseconds(1));
   if(!j->done){l.unlock();waitPump();l.lock();}
  }return j->result;
 }
 bool pump(){
  if(std::this_thread::get_id()!=owner)return false;std::shared_ptr<Job>j;
  {std::lock_guard<std::mutex>l(m);if(jobs.empty())return false;j=jobs.front();jobs.pop_front();}
  int result=-1;try{result=j->fn();}catch(...){result=-1;}
  {std::lock_guard<std::mutex>l(m);j->result=result;j->done=true;j->cv.notify_one();}return true;
 }
 bool waitAndPump(){
  {std::unique_lock<std::mutex>l(m);available.wait_for(l,std::chrono::milliseconds(5),[&]{return closed || !jobs.empty();});}
  return pump();
 }
 bool empty(){std::lock_guard<std::mutex>l(m);return jobs.empty();}
 void stop(){std::lock_guard<std::mutex>l(m);closed=true;available.notify_all();for(auto&j:jobs){j->result=-1;j->done=true;j->cv.notify_one();}jobs.clear();}
};
class WorkerService {
 std::atomic<Actor*>service{nullptr};std::atomic<bool>stopping{false};std::thread worker;
 public:
 explicit WorkerService(void(*started)()=nullptr){try{worker=std::thread([&,started]{if(started)started();Actor a;service.store(&a);while(!stopping.load()){a.waitAndPump();}a.stop();service.store(nullptr);});}catch(...){return;}while(!service.load())std::this_thread::yield();}
 Actor*get()const{return service.load();}
 void stop(){stopping=true;if(worker.joinable())worker.join();}
 ~WorkerService(){stop();}
 WorkerService(const WorkerService&)=delete;WorkerService&operator=(const WorkerService&)=delete;
};
}
