// engine/src/core/Application.cpp (PR-03/04)
#include "core/application.h"
#include "core/log.h"
#include "graphics/gl_loader.h"
#include "graphics/renderer.h"

#include <GLFW/glfw3.h>

#include <cmath>
#include <stdexcept>

namespace ge {

Application::Config::Config()
    : title("GameEngine"), width(1280), height(720), vsync(true),
      fixedStep(1.0 / 60.0) {}

namespace {
void glfwErrorCallback(int code, const char* description) {
    GE_LOG_ERROR("GLFW error " << code << ": "
                               << (description != nullptr ? description : "unknown"));
}

void* glfwProcAddress(const char* name) {
    return reinterpret_cast<void*>(glfwGetProcAddress(name));
}
} // namespace

Application::Application(const Config& config) : m_config(config) {
    // 1. Logging first (PR-03 ordering).
    ge::Logger::init(LogLevel::Info);

    // 2. GLFW session is owned here, once, before any window work.
    glfwSetErrorCallback(glfwErrorCallback);
    if (glfwInit() != GLFW_TRUE) {
        throw std::runtime_error("Application: glfwInit failed");
    }

    // 3. Window creation (throws on failure; destructor unwinds GLFW).
    try {
        m_window = new Window(m_config.title, m_config.width, m_config.height,
                              m_config.vsync);
    } catch (...) {
        glfwTerminate();
        throw;
    }

    // 4. Make the context current and load GL before any GL call (PR-03).
    glfwMakeContextCurrent(m_window->getNativeWindow());
    if (!gl::loadGL(glfwProcAddress)) {
        delete m_window;
        m_window = nullptr;
        glfwTerminate();
        throw std::runtime_error("Application: GL loader failed to resolve entry points");
    }

    // 5. Renderer/GPU state can now touch GL safely.
    Renderer::init();

    // 6. Fixed-step scheduling (PR-04).
    m_clock.setFixedStep(m_config.fixedStep);
    m_clock.setMaxElapsed(0.25); // stall clamp: never simulate more than 250ms
    m_clock.setMaxStepsPerFrame(8);

    m_window->setEventCallback([this](Event& event) { onEvent(event); });

    GE_LOG_INFO("Application initialized: " << m_config.title);
}

Application::~Application() {
    // PR-03 shutdown ordering: game-derived state is already destroyed (derived
    // destructor ran before this body). GPU resources referenced by the scene
    // must be released before the context disappears; the derived class owns
    // them and has released them in its destructor. Then: renderer state, GL
    // loader stays loaded (harmless), window, GLFW session.
    delete m_window;
    m_window = nullptr;
    glfwTerminate();
    GE_LOG_INFO("Application shut down");
}

void Application::run() {
    if (m_running) {
        GE_LOG_ERROR("Application::run called re-entrantly; ignoring");
        return;
    }
    m_running = true;

    while (m_window != nullptr && !m_window->shouldClose()) {
        m_clock.beginFrame(glfwGetTime());

        const FrameClock::FrameStep step = m_clock.endFrame();
        for (int i = 0; i < step.steps; ++i) {
            update(m_clock.fixedStep());
        }
        if (step.steps == 0) {
            // No simulation step this frame; still render the interpolated
            // state so the display keeps presenting.
        }
        render(step.interpolation);

        m_window->update(); // poll events, then swap (PR-04 ordering)
    }

    m_running = false;
}

} // namespace ge
