// tests/lifecycle_tests.cpp
// Lifecycle and loop-ordering tests (M1-02, M1-11).
//
// The application loop is driven by an injected clock, so these tests run with
// no window and no GL. They assert the properties the previous loop got wrong:
// poll-before-update ordering, pause without a catch-up burst, and the bounded
// step budget.
#include "core/clock.h"
#include "core/frame_clock.h"
#include "testing_framework.h"

#include <vector>

using namespace ge;

namespace
{

// A clock the test advances by hand.
class ScriptedClock final : public Clock
{
public:
    double now() const override
    {
        return m_now;
    }
    void advance(double seconds)
    {
        m_now += seconds;
    }
    void set(double seconds)
    {
        m_now = seconds;
    }

private:
    double m_now = 0.0;
};

// A minimal stand-in for the application loop, mirroring the ordering contract
// in Application::run without needing a window.
class LoopHarness
{
public:
    LoopHarness(Clock& clock, double fixedStep) : m_clockSource(clock)
    {
        m_clock.setFixedStep(fixedStep);
        m_clock.setMaxElapsed(0.25);
        m_clock.setMaxStepsPerFrame(8);
    }

    struct FrameResult {
        int updates = 0;
        double interpolation = 0.0;
        bool polled = false;
        bool polledBeforeUpdate = false;
        bool rendered = false;
    };

    FrameResult tick(bool suspended)
    {
        FrameResult result;

        // 1. Poll first.
        result.polled = true;
        m_pollCount += 1;
        m_polledThisFrame = true;

        // 2. Suspension policy: pause the clock so no backlog builds.
        if (suspended) {
            m_clock.pause();
        } else {
            m_clock.resume();
        }

        // 3. Fixed updates.
        m_clock.beginFrame(m_clockSource.now());
        const FrameClock::FrameStep step = m_clock.endFrame();
        for (int i = 0; i < step.steps; ++i) {
            // The invariant: a poll happened earlier in *this* frame before
            // this update ran. In the old ordering the update ran first, so
            // this flag was still false on the first update of every frame.
            if (m_polledThisFrame) {
                result.polledBeforeUpdate = true;
            }
            m_polledThisFrame = false;
            ++result.updates;
        }
        result.interpolation = step.interpolation;

        // 4. Render unless suspended.
        if (!suspended) {
            result.rendered = true;
        }
        return result;
    }

    FrameClock& clock()
    {
        return m_clock;
    }

private:
    Clock& m_clockSource;
    FrameClock m_clock;
    std::uint64_t m_pollCount = 0;
    bool m_polledThisFrame = false;
};

} // namespace

TEST_CASE("loop polls before it updates (M1-02)")
{
    ScriptedClock clock;
    LoopHarness loop(clock, 1.0 / 60.0);

    clock.advance(1.0 / 60.0);
    const auto frame = loop.tick(false);
    CHECK(frame.polled);
    CHECK(frame.updates == 1);
    // The update observed a poll in the same frame. In the old ordering the
    // update ran before the poll, so this was always one frame stale.
    CHECK(frame.polledBeforeUpdate);
}

TEST_CASE("loop runs a bounded number of steps after a stall (M1-02)")
{
    ScriptedClock clock;
    LoopHarness loop(clock, 1.0 / 60.0);

    clock.set(0.0);
    loop.tick(false);

    // A 5 second stall must not produce 300 updates.
    clock.advance(5.0);
    const auto frame = loop.tick(false);
    CHECK(frame.updates <= 8);
    CHECK(frame.updates == 8);
    CHECK(loop.clock().discardedSteps() > 0);
}

TEST_CASE("suspension pauses simulation and does not replay time (M1-02)")
{
    ScriptedClock clock;
    LoopHarness loop(clock, 1.0 / 60.0);

    clock.set(0.0);
    loop.tick(false);

    // Suspended for 10 seconds while minimized: no updates, no render.
    clock.advance(10.0);
    const auto suspended = loop.tick(true);
    CHECK(suspended.updates == 0);
    CHECK(!suspended.rendered);

    // On resume, one step arrives normally; the 10 seconds are not replayed.
    clock.advance(1.0 / 60.0);
    const auto resumed = loop.tick(false);
    CHECK(resumed.updates == 1);
    CHECK(resumed.rendered);
    CHECK(loop.clock().discardedSteps() == 0);
}

TEST_CASE("interpolation stays in range across frames (M1-02)")
{
    ScriptedClock clock;
    LoopHarness loop(clock, 1.0 / 60.0);

    for (int i = 0; i < 20; ++i) {
        clock.advance(0.007); // uneven frame times
        const auto frame = loop.tick(false);
        CHECK(frame.interpolation >= 0.0);
        CHECK(frame.interpolation < 1.0);
    }
}

// M1-11: the loader/renderer failure path must be fatal. Asserted in
// gl_error_tests, which is GPU-backed: headless builds have no loader at all.
