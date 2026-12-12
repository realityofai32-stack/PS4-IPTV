/* SPDX-License-Identifier: GPL-3.0-or-later
 * Candidate adapter for the existing FFmpeg YUV420P/mpv path. Not linked into
 * stable V7. Native sequencing/layouts are the physically tested CORE path.
 * Explicit owner-thread use; no watchdog cancellation or destructor unmapping.
 */
#pragma once
#include "../../src/player/hwdec/hwdec_core.h"
#include "../../src/player/hwdec/videodec2_abi.h"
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
 Api api;std::thread::id owner,codecOwner;hwdec::Traits traits;Block compute,cpu,gpu,shared;std::array<Block,5> input{};unsigned inputCount{2};std::array<Block,8> output{};
 std::array<bool,8> held{};std::array<Stamp,64> stamps{};void*queue{};void*decoder{};uint8_t*staging{};size_t staging_size{},frame_size{};
 vd2::OutputInfo readyInfo{};int ready{-1};uint64_t nextId{1},calls{};bool waitingIdr{true},broken{};Stats metrics;
 bool onOwner()const;bool onDecoder()const;int fail(int32_t,bool=false);bool block(Block&,size_t,size_t,unsigned);int take(const vd2::OutputInfo&,int,Frame&);
 int video(const uint8_t*,size_t,int64_t,int64_t,Frame&);
 public:
 explicit Session(Api a);~Session();Session(const Session&)=delete;Session&operator=(const Session&)=delete;
 bool open(const hwdec::Traits&,unsigned pipeline=1);bool bindDecoderThread(std::thread::id);int decode(const uint8_t*,size_t,int64_t,int64_t,Frame&);int drain(Frame&);
 bool copy(uint8_t*,int,uint8_t*,int,uint8_t*,int);bool reset();bool close();const Stats&stats()const{return metrics;}
 bool active()const{return decoder!=nullptr;}bool faulted()const{return broken;}bool uncertain()const{return metrics.uncertain;}
};
}
