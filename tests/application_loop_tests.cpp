// tests/application_loop_tests.cpp
// The real Application::run loop (M1-02), with a window and a clock the test
// controls. lifecycle_tests.cpp checks the loop's ordering contract on a
// mirror without a window; this binary checks what only the real loop does:
// where the first frame's time starts, and how a suspended frame waits.
//
// It needs a window, so it is a separate GL-labelled binary that exits 77
// (SKIPPED) when no display is available.
#include "core/application.h"
#include "core/clock.h"
#include "testing_framework.h"

#include <chrono>
#include <cstdio>
#include <exception>
#include <functional>

namespace
{

// Real elapsed time on top of a chosen epoch. It counts how often the loop
// samples it: once when run() starts and once per frame.
class CountingClock final : public ge::Clock
{
public:
    explicit CountingClock(double epoch) : m_epoch(epoch) {}

    double now() const override
    {
        ++samples;
        const double seconds = elapsed();
        if (onSample) {
            onSample(seconds);
        }
        return m_epoch + seconds;
    }

    double elapsed() const
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - m_start).count();
    }

    mutable int samples = 0;
    std::function<void(double)> onSample;

private:
    double m_epoch;
    std::chrono::steady_clock::time_point m_start = std::chrono::steady_clock::now();
};

ge::Application::Config loopConfig()
{
    ge::Application::Config config;
    config.title = "application_loop_tests";
    config.width = 64;
    config.height = 64;
    config.vsync = false; // a busy loop must not be hidden by swap throttling
    return config;
}

class LoopApp final : public ge::Application
{
public:
    LoopApp(double epoch, bool suspended)
        : Application(loopConfig()), clock(epoch), m_suspended(suspended)
    {
        setClock(&clock);
    }

    bool isSuspended() const override
    {
        return m_suspended || Application::isSuspended();
    }

    CountingClock clock;
    int updates = 0;
    int renders = 0;
    int suspendedFrames = 0;
    int updatesBeforeFirstRender = -1;

protected:
    void update(double /*stepDelta*/) override
    {
        ++updates;
    }

    void render(double /*alpha*/) override
    {
        if (renders == 0) {
            updatesBeforeFirstRender = updates;
        }
        ++renders;
        quit();
    }

    void suspendedFrame() override
    {
        ++suspendedFrames;
    }

private:
    bool m_suspended;
};

} // namespace

TEST_CASE("the first frame does not count the clock's epoch as elapsed time")
{
    // A steady clock five thousand seconds past its epoch, like one reporting
    // system uptime. The old loop measured the first frame from zero, so it
    // clamped to 250 ms and ran eight fixed steps before the first render.
    LoopApp app(5000.0, false);
    app.run();
    CHECK(app.renders == 1);
    CHECK(app.updatesBeforeFirstRender <= 1);
    CHECK(app.discardedSteps() == 0);
}

TEST_CASE("a suspended loop waits for events instead of spinning")
{
    LoopApp app(0.0, true);
    app.clock.onSample = [&app](double elapsed) {
        if (elapsed > 0.3) {
            app.quit();
        }
    };
    app.run();
    // With a 0.1 s wait per suspended frame, 0.3 s is a handful of frames. The
    // old loop polled without waiting and ran thousands.
    CHECK(app.clock.samples < 50);
    CHECK(app.renders == 0);
    CHECK(app.updates == 0);
}

TEST_CASE("a suspended loop keeps calling suspendedFrame, so a game can stay connected")
{
    // A minimized game client must keep servicing its connection: the server
    // drops a client that goes quiet for 15 s. update() and render() stop, so
    // the loop needs a hook that keeps running, at least every 0.1 s.
    LoopApp app(0.0, true);
    app.clock.onSample = [&app](double elapsed) {
        if (elapsed > 0.5) {
            app.quit();
        }
    };
    app.run();
    CHECK(app.renders == 0);
    CHECK(app.updates == 0);
    CHECK(app.suspendedFrames >= 4);
}

int main()
{
    try {
        const LoopApp probe(0.0, false);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[gl] no window available (%s); skipping (exit 77)\n", error.what());
        return 77;
    }
    return testfw::runAll();
}
