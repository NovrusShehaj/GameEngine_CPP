// engine/include/core/clock.h
// Monotonic time source behind an interface (M1-02).
//
// The application loop needs a clock, and loop ordering must be testable
// without a window or a real clock. Tests inject a scripted clock; the
// platform build uses the window library's monotonic timer. FrameClock itself
// stays a pure accumulator with no clock dependency.
#pragma once

namespace ge
{

class Clock
{
public:
    virtual ~Clock();

    // Seconds since an unspecified epoch, monotonic and unaffected by wall
    // clock changes. Only differences are meaningful.
    virtual double now() const = 0;
};

// Real monotonic clock from the C++ standard library. Used by headless builds
// and by the windowed application when the platform layer does not override it.
class SteadyClock final : public Clock
{
public:
    double now() const override;
};

} // namespace ge
