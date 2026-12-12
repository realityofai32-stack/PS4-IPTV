// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <string>

namespace gpu { class Gpu; }

namespace gpuprobe {
    bool transfers(gpu::Gpu &gpu, bool garlic, std::string &result);
    bool motion(gpu::Gpu &gpu, std::string &result);
}
