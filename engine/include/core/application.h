// engine/include/core/application.h
// Application: owns the window library session, the single Window, the RHI
// device, the job system, and drives a fixed-step loop (M1-02, M3-01, M3-08).
//
// Destruction order is explicit: derived-class GPU/render resources first
// (their destructors run before ~Application), then the RHI device, then the
// Window (which destroys the context), then the window library session.
#pragma once

#include "core/clock.h"
#include "core/events.h"
#include "core/frame_clock.h"
#include "core/job_system.h"
#include "core/window.h"
#include "rhi/rhi_device.h"

#include <cstdint>
#include <memory>
#include <string>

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
        bool debugContext = false; // GL debug context + KHR_debug (M1-09, M3-01)
        FrameClock::Seconds fixedStep = 1.0 / 60.0;
        bool pauseWhenUnfocused = false;
        std::uint32_t workerThreads = 0;
    };

    Application() : Application(Config{}) {}
    explicit Application(const Config& config);
    virtual ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;
    Application(Application&&) = delete;
    Application& operator=(Application&&) = delete;

    void run();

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
    rhi::IDevice& rhiDevice()
    {
        return *m_rhiDevice;
    }
    const rhi::IDevice& rhiDevice() const
    {
        return *m_rhiDevice;
    }
    JobSystem& jobSystem()
    {
        return m_jobSystem;
    }

protected:
    virtual void update(double stepDelta) = 0;
    virtual void render(double alpha) = 0;
    virtual void onEvent(Event& event)
    {
        (void)event;
    }
    // Whether the current frame is suspended: no fixed updates, no render, and
    // the loop waits for events instead of spinning. The default suspends while
    // the window is minimized, or unfocused when Config::pauseWhenUnfocused is
    // set.
    virtual bool isSuspended() const;
    // Called once per loop iteration while suspended, in place of the fixed
    // updates and render. The loop wakes at least every 0.1 s then, so work
    // that must not stop while the window is minimized (servicing a network
    // connection, for one) goes here.
    virtual void suspendedFrame() {}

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

    JobSystem m_jobSystem;
    std::unique_ptr<Window> m_window;
    std::unique_ptr<rhi::IDevice> m_rhiDevice;
    bool m_running = false;
    bool m_quitRequested = false;
    bool m_initialized = false;
};

} // namespace ge
