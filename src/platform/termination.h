// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
namespace exitflow {
enum class Stage : uint32_t { Running, Requested, SaveProgress, StopMpv, MpvIdle, FreeRender, DestroyMpv, NativeCleanup, StopJobs, JoinWorkers, FreeGraphics, SystemExit, AtExit, NativeDecode, NativeDrain, NativeCopy, NativeReset, DestroyScreens, DestroyApplication,
    StopDownloads, NetworkShutdown /* NG17-FIX3 */ };
enum class Role : uint32_t { Main, CodecWorker, ClientWorker, Other };
// Handler: record to pre-opened descriptors and set a lock-free flag ONLY.
// No mpv, SDL, native decoder calls, locks, allocation or C++ teardown in a signal.
void initialize(const std::string &directory, const std::string &build = "");   // NG15: build: in the file's name
void auditAtExit();
void foreignGraphicsExit();
bool requested();int requestedSignal();
// Diagnostic label for the trace, recorded when it changes (main thread): which state a Close ended in.
// NG16-FIX1: the work the crash guards judge (app/crash_guard.h): a hardware session, a steady one (300 pictures), one
// the decoder stopped itself (a handled fault); video processing and drawing on the graphics processor, steady after 10 s
enum Context : uint32_t { HardwareSetting=1, NativeModules=2, VideoPlayer=4, HardwareSession=8, HardwareSteady=16,
    HardwareStopped=32, Processing=64, ProcessingSteady=128, GpuDrawing=256, GpuSteady=512, ExtendedSession=1024,
    SystemUi=2048 /* NG17-FIX3: the system's home screen / quick menu over V7, or V7 in the background */ };
// this run's trace number (V7-Player-<build>-lifecycle-runNNNNNN.bin), 0 = no trace
unsigned runNumber();
void context(uint32_t bits);
// Startup of playback and video processing: one small record each, written before the work begins (plain appends,
// which survive the end of the process). Together with the thread's number they show what a failed start was doing.
// Append only: tests/v7-ng6/read_crash.py knows the numbers.
enum class Step : uint32_t { PlaybackOpen=1, FileLoaded, FirstPicture, FilterOpen, PoolCreate, PoolReady, WorkerStart,
    SessionReady, FirstInput, FeederCreate, FeederStart, FirstPrepare, FirstPair, FirstPull, FirstFrameOut, FilterClose,
    RenderCreate, FirstRender };
void step(Step);
void threadRole(Role);void phase(Stage);void boundary(Stage,bool before);
const char*stageName(Stage);
void markCodecThread();void markClientThread();
}
