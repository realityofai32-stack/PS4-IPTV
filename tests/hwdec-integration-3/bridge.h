/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "actor.h"
#include "session.h"
#include "../hwdec-suite-1/dataset.h"
#include <string>
namespace hwi {
struct Spec {const char*id;const char*path;const SuiteAsset*asset;unsigned pipeline,loops;bool software,inject,seek,subtitles;unsigned seconds,expectedFrames;bool worker{},fullPixels{};};
struct Outcome {Stats stats;unsigned hashes{},hashFailures{},backwards{};bool clean{};};
Outcome outcome();void initialize(Actor*,Actor*codecWorker=nullptr);void begin(const Spec*);std::string finish();void forceCleanup();bool unsafe();bool injectionOccurred();
}
