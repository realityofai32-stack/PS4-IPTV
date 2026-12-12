/* SPDX-License-Identifier: GPL-3.0-or-later
 * Candidate adapter for the existing FFmpeg YUV420P/mpv path. Not linked into
 * stable V7. Native sequencing/layouts are the physically tested CORE path.
 * Explicit owner-thread use; no watchdog cancellation or destructor unmapping.
 */
#pragma once
#include "../hwdec_core.h"
#include "../videodec2_abi.h"
#include <array>
#include <thread>
#include <cstdint>
namespace hwi {
struct Api {
 vd2::QueryComputeMemoryInfoFn queryCompute{};vd2::AllocateComputeQueueFn queue{};vd2::ReleaseComputeQueueFn releaseQueue{};
 vd2::QueryDecoderMemoryInfoFn queryDecoder{};vd2::CreateDecoderFn create{};vd2::DeleteDecoderFn destroy{};
 vd2::DecodeFn decode{};vd2::FlushFn drain{};vd2::ResetFn reset{};vd2::GetPictureInfoFn picture{};
 void*(*allocate)(size_t,size_t,unsigned){};bool(*release)(void*,size_t){};
 uint64_t(*clock)(){};void(*trace)(const char*,bool,int64_t){};
};
struct Stats {uint64_t submitted{},frames{},copied{},decode_us{},stage_us{},planar_us{},direct_bytes{},peak_direct_bytes{},resets{},flush_calls{},sessions{};int32_t error{};bool uncertain{};};
struct Frame {int width{},height{};int64_t pts{INT64_MIN};uint64_t identity{};};
class Session {
 struct Block {void*p{};size_t n{};};struct Stamp {uint64_t id{};int64_t pts{};bool live{};};
 Api api;std::thread::id owner,codecOwner;hwdec::Traits traits;Block compute,cpu,gpu,shared;std::array<Block,hwdec::MAX_DEPTH+1> input{};unsigned inputCount{2};std::array<Block,hwdec::MAX_OUTPUTS> output{};unsigned outputCount{8};
 std::array<bool,hwdec::MAX_OUTPUTS> held{};std::array<Stamp,64> stamps{};void*queue{};void*decoder{};uint8_t*staging{};size_t staging_size{},frame_size{};
 vd2::OutputInfo readyInfo{};int ready{-1};int dpb{4};bool extended{};uint64_t nextId{1},calls{};bool waitingIdr{true},broken{};Stats metrics;
 bool onOwner()const;bool onDecoder()const;int fail(int32_t,bool=false);bool block(Block&,size_t,size_t,unsigned);int take(const vd2::OutputInfo&,int,Frame&);
 int video(const uint8_t*,size_t,int64_t,int64_t,Frame&);
 public:
 // V7 result codes of take() / decode(): each check has its own, so a log names the failed one.
 // Content faults (the picture or the stream, not a native call) allow a new session for the next video.
 enum Fault:int {FAULT_BUFFER=-3101,FAULT_ORDER=-3102,FAULT_RECORD=-3103,FAULT_ERROR_FRAME=-3104,FAULT_PICTURES=-3105,FAULT_CODEC=-3106,FAULT_SIZE=-3107,FAULT_PITCH=-3108,FAULT_BYTES=-3109,FAULT_COLOUR=-3014,FAULT_CROP=-3015,FAULT_SPS=-3030};
 static bool contentFault(int code){return code==FAULT_ERROR_FRAME || code==FAULT_SIZE || code==FAULT_COLOUR || code==FAULT_CROP || code==FAULT_SPS;}
 explicit Session(Api a);~Session();Session(const Session&)=delete;Session&operator=(const Session&)=delete;
 bool open(const hwdec::Traits&,const hwdec::Plan&);bool bindDecoderThread(std::thread::id);int decode(const uint8_t*,size_t,int64_t,int64_t,Frame&);int drain(Frame&);
 bool copy(uint8_t*,int,uint8_t*,int,uint8_t*,int);bool reset();bool close();const Stats&stats()const{return metrics;}
 bool active()const{return decoder!=nullptr;}bool faulted()const{return broken;}bool uncertain()const{return metrics.uncertain;}
};
}
