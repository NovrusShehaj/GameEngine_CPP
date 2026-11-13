// engine/src/core/clock.cpp (M1-02)
#include "core/clock.h"

#include <chrono>

namespace ge
{

Clock::~Clock() = default;

double SteadyClock::now() const
{
    using ClockType = std::chrono::steady_clock;
    const auto elapsed = ClockType::now().time_since_epoch();
    return std::chrono::duration<double>(elapsed).count();
}

} // namespace ge
