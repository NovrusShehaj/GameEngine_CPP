// tests/frame_clock_tests.cpp (PR-04)
#include "core/frame_clock.h"
#include "testing_framework.h"

using ge::FrameClock;

TEST_CASE("clock runs exact 60Hz steps at 1/60 intervals")
{
    FrameClock clock(1.0 / 60.0, 0.25, 8);
    clock.beginFrame(0.0);
    clock.beginFrame(1.0 / 60.0);
    auto step = clock.endFrame();
    CHECK(step.steps == 1);
    CHECK(step.interpolation >= 0.0 && step.interpolation < 1.0);
    // Interpolation should be ~0 right after the consumed step.
    CHECK(step.interpolation < 1e-9);
}

TEST_CASE("clock accumulates two half steps into one update")
{
    FrameClock clock(1.0 / 60.0, 0.25, 8);
    clock.beginFrame(0.0);
    clock.beginFrame(1.0 / 120.0);
    auto first = clock.endFrame();
    CHECK(first.steps == 0);
    clock.beginFrame(2.0 / 120.0);
    auto second = clock.endFrame();
    CHECK(second.steps == 1);
}

TEST_CASE("one second frame runs at most 8 steps and discards the backlog")
{
    FrameClock clock(1.0 / 60.0, 0.25, 8);
    clock.beginFrame(0.0);
    clock.beginFrame(1.0); // 1 second stall, clamped to 0.25s = 15 steps
    auto step = clock.endFrame();
    CHECK(step.steps == 8);             // capped at maxStepsPerFrame
    CHECK(clock.discardedSteps() == 7); // 15 total - 8 executed
}

TEST_CASE("nonfinite and negative timestamps are ignored")
{
    FrameClock clock(1.0 / 60.0, 0.25, 8);
    clock.beginFrame(0.0);
    clock.beginFrame(1.0);          // establish lastNow = 1.0
    clock.endFrame();               // consume the elapsed time
    clock.beginFrame(std::nan("")); // nonfinite: ignored, elapsed 0
    auto stepA = clock.endFrame();
    CHECK(stepA.steps == 0);
    clock.beginFrame(-5.0); // earlier than lastNow: ignored, elapsed 0
    auto stepB = clock.endFrame();
    CHECK(stepB.steps == 0);
}

TEST_CASE("pause freezes simulation and resume does not replay time")
{
    FrameClock clock(1.0 / 60.0, 0.25, 8);
    clock.beginFrame(0.0);
    clock.pause();
    clock.beginFrame(10.0); // 10 seconds pass while paused
    auto step = clock.endFrame();
    CHECK(step.steps == 0);
    CHECK(clock.discardedSteps() == 0); // no backlog built up
    clock.resume();
    clock.beginFrame(10.0 + 1.0 / 60.0);
    auto resumed = clock.endFrame();
    CHECK(resumed.steps == 1); // exactly one step after resume
}

TEST_CASE("configuration clamps invalid values")
{
    FrameClock clock;
    clock.setFixedStep(0.0); // ignored: keeps 1/60
    CHECK(clock.fixedStep() > 0.0);
    clock.setMaxStepsPerFrame(0); // clamped to 1
    CHECK(clock.maxStepsPerFrame() == 1);
    clock.setMaxElapsed(0.001); // clamped up to one fixed step
    CHECK(clock.maxElapsed() >= clock.fixedStep());
}
