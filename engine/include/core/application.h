// engine/include/core/application.h
// Application (PR-02/03/04): owns the GLFW session, the single Window, and the
// fixed-step game loop. Destruction order is explicit: derived-class resources
// first, then the Window, then GLFW termination (PR-03).
//
// M1 scope: one window, one owning thread. Repeated run() calls on the same
// instance are rejected deterministically (the loop is over once the window
// closes).
#pragma once

#include "core/frame_clock.h"
#include "core/window.h"

#include <cstdint>

namespace ge {

class Application {
public:
    struct Config {
        // Defined out-of-line in Application.cpp: default member initializers
        // of a nested class cannot be used in a default argument inside the
        // enclosing class, so the defaults live in the constructor.
        Config();

        std::string title;
        std::uint32_t width;
        std::uint32_t height;
        bool vsync;
        FrameClock::Seconds fixedStep;
    };

    explicit Application(const Config& config = Config{});
    virtual ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;
    Application(Application&&) = delete;
    Application& operator=(Application&&) = delete;

    // Runs the loop until the window closes. Polls events first, runs bounded
    // fixed updates, then one interpolated render per frame (PR-04).
    void run();

    std::uint64_t discardedSteps() const { return m_clock.discardedSteps(); }

protected:
    // Fixed-rate simulation step (PR-04). Called 0..8 times per frame.
    virtual void update(double stepDelta) = 0;
    // One render pass per frame. alpha interpolates between the last two
    // simulation states, in [0, 1).
    virtual void render(double alpha) = 0;

    // Called for every window/input event before the update pass.
    virtual void onEvent(Event& event) { (void)event; }

    Window& window() { return *m_window; }
    const Window& window() const { return *m_window; }

private:
    Config m_config;
    FrameClock m_clock;
    // Owned; constructed in the body after GLFW init succeeds (PR-03).
    Window* m_window = nullptr;
    bool m_running = false;
};

} // namespace ge
