#include <chrono>
#include "platform/clock.h"
namespace clockx { double monotonic() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); } }
