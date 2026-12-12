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
 std::thread::id owner{std::this_thread::get_id()};std::mutex m;std::deque<std::shared_ptr<Job>>jobs;bool closed{};
 public:
 std::thread::id ownerId()const{return owner;}
 int call(std::function<int()>fn){
  if(std::this_thread::get_id()==owner)return fn();
  auto j=std::make_shared<Job>();j->fn=std::move(fn);std::unique_lock<std::mutex>l(m);if(closed || jobs.size()>=16)return -1;jobs.push_back(j);
  j->cv.wait(l,[&]{return j->done;});return j->result;
 }
 bool pump(){
  if(std::this_thread::get_id()!=owner)return false;std::shared_ptr<Job>j;
  {std::lock_guard<std::mutex>l(m);if(jobs.empty())return false;j=jobs.front();jobs.pop_front();}
  int result=-1;try{result=j->fn();}catch(...){result=-1;}
  {std::lock_guard<std::mutex>l(m);j->result=result;j->done=true;j->cv.notify_one();}return true;
 }
 bool empty(){std::lock_guard<std::mutex>l(m);return jobs.empty();}
 void stop(){std::lock_guard<std::mutex>l(m);closed=true;for(auto&j:jobs){j->result=-1;j->done=true;j->cv.notify_one();}jobs.clear();}
};
class WorkerService {
 std::atomic<Actor*>service{nullptr};std::atomic<bool>stopping{false};std::thread worker;
 public:
 WorkerService(){try{worker=std::thread([&]{Actor a;service.store(&a);while(!stopping.load()){if(!a.pump())std::this_thread::sleep_for(std::chrono::milliseconds(1));}a.stop();service.store(nullptr);});}catch(...){return;}while(!service.load())std::this_thread::yield();}
 Actor*get()const{return service.load();}
 void stop(){stopping=true;if(worker.joinable())worker.join();}
 ~WorkerService(){stop();}
 WorkerService(const WorkerService&)=delete;WorkerService&operator=(const WorkerService&)=delete;
};
}
