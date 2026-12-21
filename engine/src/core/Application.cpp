// engine/src/core/Application.cpp (M1-01, M1-02, M1-09, M1-11)
#include "core/application.h"
#include "core/log.h"
#include "graphics/gl_enums.h"
#include "graphics/gl_loader.h"
#include "graphics/renderer.h"

#include <GLFW/glfw3.h>

// GLFW's header defines GL_VERSION, GL_RENDERER and friends as preprocessor
// macros, which would rewrite the engine's gl:: enumerators. The engine keeps
// its GL surface in gl_enums.h with the specification's names, so the macros
// are dropped here at the platform boundary.
#undef GL_VERSION
#undef GL_RENDERER
#undef GL_VENDOR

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

// Tracks whether the library session is live so the destructor never
// terminates a session it did not start.
bool g_glfwInitialized = false;

// How long a suspended frame waits for events before looping again.
constexpr double kSuspendedWaitSeconds = 0.1;

std::string glVersionString()
{
    // GLFW defines GL_VERSION and GL_RENDERER as macros, so the engine's enum
    // spelling is used explicitly rather than through the loader names.
    const auto* version = reinterpret_cast<const char*>(gl::GetString(gl::GL_VERSION));
    const auto* renderer = reinterpret_cast<const char*>(gl::GetString(gl::GL_RENDERER));
    std::string result = version != nullptr ? version : "unknown";
    if (renderer != nullptr) {
        result += " (";
        result += renderer;
        result += ')';
    }
    return result;
}

} // namespace

Application::Application(const Config& config) : m_config(config)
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
        // The context is created and made current inside the constructor
        // (M1-01), so a thrown exception here leaves nothing to clean up but
        // the session below.
        m_window = std::make_unique<Window>(windowConfig);
    } catch (...) {
        glfwTerminate();
        g_glfwInitialized = false;
        throw;
    }

    // From here on a context is current. A loader failure is fatal: continuing
    // would issue GL calls through null entry points (M1-11 previously logged
    // and carried on).
    if (!gl::loadGL(glfwProcAddress)) {
        m_window.reset();
        glfwTerminate();
        g_glfwInitialized = false;
        throw std::runtime_error(
            "Application: OpenGL loader failed to resolve required entry points");
    }

    GE_LOG_INFO("OpenGL " << glVersionString());

    if (!Renderer::init()) {
        m_window.reset();
        glfwTerminate();
        g_glfwInitialized = false;
        throw std::runtime_error("Application: renderer initialisation failed");
    }

    m_clock.setFixedStep(m_config.fixedStep);
    m_clock.setMaxElapsed(0.25); // never simulate more than 250 ms of backlog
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

    // Renderer state goes before the context. Game/derived resources are
    // already destroyed: the derived destructor body ran before this one.
    if (m_initialized) {
        Renderer::shutdown();
    }

    m_window.reset(); // destroys the GL context
    gl::unloadGL();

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
        // 1. Poll first so this frame's input is available to this frame's
        //    update (M1-02).
        m_window->pollEvents();

        // 2. Suspension policy: a minimized window is not rendered or
        //    simulated, and the clock is paused so resuming does not replay
        //    the time spent minimized as a catch-up burst.
        const bool suspended = isSuspended();
        if (suspended) {
            m_clock.pause();
        } else {
            m_clock.resume();
        }

        // 3. Fixed-step updates. Each one sees the input edges that arrived
        //    since the previous update ended, so a frame that runs no update
        //    does not drop a press and a catch-up frame does not repeat it.
        m_clock.beginFrame(m_clockSource->now());
        const FrameClock::FrameStep step = m_clock.endFrame();
        for (int i = 0; i < step.steps; ++i) {
            const Input::FixedStepScope inputStep(m_window->input());
            update(m_clock.fixedStep());
        }

        // 4. One interpolated render.
        if (!suspended) {
            render(step.interpolation);
        }

        // 5. Present, then clear this frame's input edges.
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
