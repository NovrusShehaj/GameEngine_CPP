// engine/src/core/Application.cpp (M1-01, M1-02, M1-09, M1-11, M3-01)
//
// Invariant: defines GLFW_INCLUDE_NONE so zero OpenGL headers or symbols are
// referenced outside rhi/gl46.
#include "core/application.h"

#include "core/log.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <stdexcept>
#include <string>

namespace ge
{

namespace
{

void glfwErrorCallback(int code, const char* description)
{
    GE_LOG_ERROR("GLFW error " << code << ": "
                               << (description != nullptr ? description : "unknown"));
}

void* glfwProcAddress(const char* name)
{
    return reinterpret_cast<void*>(glfwGetProcAddress(name));
}

bool g_glfwInitialized = false;

// How long a suspended frame waits for events before looping again.
constexpr double kSuspendedWaitSeconds = 0.1;

} // namespace

Application::Application(const Config& config) : m_config(config), m_jobSystem(config.workerThreads)
{
    initialize();
}

void Application::initialize()
{
    Logger::init(LogLevel::Info);

    glfwSetErrorCallback(glfwErrorCallback);
    if (glfwInit() != GLFW_TRUE) {
        throw std::runtime_error("Application: window library initialisation failed; no display is "
                                 "available, or the platform integration is missing");
    }
    g_glfwInitialized = true;

    try {
        Window::Config windowConfig;
        windowConfig.title = m_config.title;
        windowConfig.width = m_config.width;
        windowConfig.height = m_config.height;
        windowConfig.vsync = m_config.vsync;
        windowConfig.debugContext = m_config.debugContext;
        m_window = std::make_unique<Window>(windowConfig);

        rhi::DeviceConfig rhiCfg;
        rhiCfg.enableDebugCallback = true;
        rhiCfg.enableErrorChecking = m_config.debugContext;
        m_rhiDevice = rhi::createGl46Device(glfwProcAddress, rhiCfg);
    } catch (...) {
        m_rhiDevice.reset();
        m_window.reset();
        glfwTerminate();
        g_glfwInitialized = false;
        throw;
    }

    m_clock.setFixedStep(m_config.fixedStep);
    m_clock.setMaxElapsed(0.25);
    m_clock.setMaxStepsPerFrame(8);

    m_window->setEventCallback([this](Event& event) { onEvent(event); });

    if (m_clockSource == nullptr) {
        m_clockSource = &m_steadyClock;
    }

    m_initialized = true;
    GE_LOG_INFO("Application initialized: " << m_config.title);
}

Application::~Application()
{
    if (!m_initialized && !g_glfwInitialized) {
        return;
    }

    m_rhiDevice.reset();
    m_window.reset();

    if (g_glfwInitialized) {
        glfwTerminate();
        g_glfwInitialized = false;
    }
    GE_LOG_INFO("Application shut down");
}

void Application::run()
{
    if (m_running) {
        GE_LOG_ERROR("Application::run called re-entrantly; ignoring");
        return;
    }
    if (!m_window) {
        GE_LOG_ERROR("Application::run called with no window; ignoring");
        return;
    }

    m_running = true;
    m_quitRequested = false;
    // Time starts now. Measuring the first frame from the clock's epoch (for
    // the steady clock, system uptime) ran a full burst of fixed steps before
    // anything was drawn.
    m_clock.restart(m_clockSource->now());

    while (!m_window->shouldClose() && !m_quitRequested) {
        m_window->pollEvents();

        const bool suspended = isSuspended();
        if (suspended) {
            m_clock.pause();
        } else {
            m_clock.resume();
        }

        // Each fixed update sees the input edges that arrived since the
        // previous update ended, so a frame that runs no update does not drop
        // a press and a catch-up frame does not repeat it.
        m_clock.beginFrame(m_clockSource->now());
        const FrameClock::FrameStep step = m_clock.endFrame();
        for (int i = 0; i < step.steps; ++i) {
            const Input::FixedStepScope inputStep(m_window->input());
            update(m_clock.fixedStep());
        }

        if (suspended) {
            suspendedFrame();
        } else {
            render(step.interpolation);
        }

        present();
        m_window->input().newFrame();

        // 6. A suspended frame drew nothing, so block until the next event,
        //    with a short timeout so a quit request is still seen promptly.
        //    Polling here kept a core at 100% while the window was minimized.
        if (suspended) {
            m_window->waitEvents(kSuspendedWaitSeconds);
        }
    }

    m_running = false;
}

bool Application::isSuspended() const
{
    return m_window->isMinimized() || (m_config.pauseWhenUnfocused && !m_window->isFocused());
}

void Application::present()
{
    if (!m_window) {
        return;
    }
    m_window->swapBuffers();
}

} // namespace ge
