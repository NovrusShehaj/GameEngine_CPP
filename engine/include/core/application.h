// engine/include/core/application.h
// Application: owns the window library session, the single Window, the GL
// loader and the renderer, and drives a fixed-step loop.
//
// Loop order (M1-02): poll events -> sample clock -> fixed updates -> render ->
// swap. The previous order updated and rendered before polling, so every frame
// acted on last frame's input.
//
// Destruction order is explicit and documented: derived-class resources first
// (their destructors run before this one's body), then renderer GL state, then
// the Window (which destroys the context), then the window library session.
//
// M1 scope: one window, one owning thread. run() is not re-entrant.
#pragma once

#include "core/clock.h"
#include "core/events.h"
#include "core/frame_clock.h"
#include "core/window.h"

#include <cstdint>
#include <memory>

namespace ge
{

class Application
{
public:
    struct Config {
        std::string title = "GameEngine";
        std::uint32_t width = 1280;
        std::uint32_t height = 720;
        bool vsync = true;
        bool debugContext = false; // GL debug context + KHR_debug (M1-09)
        FrameClock::Seconds fixedStep = 1.0 / 60.0;
        // Pause simulation while the window is unfocused. Minimized always
        // pauses; this covers alt-tab.
        bool pauseWhenUnfocused = false;
    };

    // Two constructors instead of `const Config& = Config{}`: a nested class's
    // default member initializers are not complete until the enclosing class
    // is, so a default argument of Config{} in this position is ill-formed.
    Application() : Application(Config{}) {}
    explicit Application(const Config& config);
    virtual ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;
    Application(Application&&) = delete;
    Application& operator=(Application&&) = delete;

    // Runs until the window closes. Throws std::runtime_error if the window,
    // GL loader or renderer cannot be initialised.
    void run();

    // Requests a clean exit after the current frame.
    void quit()
    {
        m_quitRequested = true;
    }

    std::uint64_t discardedSteps() const
    {
        return m_clock.discardedSteps();
    }
    FrameClock& frameClock()
    {
        return m_clock;
    }
    Window& window()
    {
        return *m_window;
    }
    const Window& window() const
    {
        return *m_window;
    }
    Input& input()
    {
        return m_window->input();
    }

protected:
    // Fixed-rate simulation step. Called 0..maxStepsPerFrame times per frame.
    virtual void update(double stepDelta) = 0;
    // One render pass per frame. `alpha` interpolates in [0, 1).
    virtual void render(double alpha) = 0;
    // Called for every window/input event during the poll phase.
    virtual void onEvent(Event& event)
    {
        (void)event;
    }
    // Whether the current frame is suspended: no fixed updates, no render, and
    // the loop waits for events instead of spinning. The default suspends while
    // the window is minimized, or unfocused when Config::pauseWhenUnfocused is
    // set.
    virtual bool isSuspended() const;

    // Replaces the clock before the loop starts. Tests inject a scripted clock
    // to drive the loop deterministically; the default is monotonic time.
    void setClock(Clock* clock)
    {
        m_clockSource = clock;
    }

private:
    void initialize();
    void present();

    Config m_config;
    FrameClock m_clock;
    SteadyClock m_steadyClock;
    Clock* m_clockSource = nullptr;

    std::unique_ptr<Window> m_window;
    bool m_running = false;
    bool m_quitRequested = false;
    bool m_initialized = false;
};

} // namespace ge
