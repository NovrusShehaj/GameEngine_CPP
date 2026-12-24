// engine/src/core/window.cpp (M1-01, M1-02, M1-08, M1-10, M1-13)
#include "core/window.h"
#include "core/log.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <stdexcept>
#include <utility>

namespace ge
{

namespace
{

// D-02 (M3-01): OpenGL 4.6 Core Profile behind ge::rhi; macOS is dropped.
constexpr int kContextVersionMajor = 4;
constexpr int kContextVersionMinor = 6;

Window* windowFrom(GLFWwindow* window)
{
    return static_cast<Window*>(glfwGetWindowUserPointer(window));
}

// M1-13: translate window-library codes into engine enums at the boundary so
// no game code depends on library constants.
Key translateKey(int key)
{
    return keyFromNativeCode(key);
}

std::uint8_t translateMods(int mods)
{
    const auto umods = static_cast<unsigned int>(mods);
    const int shift = (umods & static_cast<unsigned int>(GLFW_MOD_SHIFT)) != 0u ? 1 : 0;
    const int control = (umods & static_cast<unsigned int>(GLFW_MOD_CONTROL)) != 0u ? 1 : 0;
    const int alt = (umods & static_cast<unsigned int>(GLFW_MOD_ALT)) != 0u ? 1 : 0;
    const int super = (umods & static_cast<unsigned int>(GLFW_MOD_SUPER)) != 0u ? 1 : 0;
    const int caps = (umods & static_cast<unsigned int>(GLFW_MOD_CAPS_LOCK)) != 0u ? 1 : 0;
    const int num = (umods & static_cast<unsigned int>(GLFW_MOD_NUM_LOCK)) != 0u ? 1 : 0;
    return modifiersFromNativeBits(shift, control, alt, super, caps, num);
}

} // namespace

// --- Native callbacks -------------------------------------------------------
void Window::sizeCallback(GLFWwindow* window, int width, int height)
{
    Window* self = windowFrom(window);
    if (self == nullptr || width <= 0 || height <= 0) {
        return;
    }
    self->m_width = static_cast<std::uint32_t>(width);
    self->m_height = static_cast<std::uint32_t>(height);
    WindowResizeEvent event(width, height);
    self->dispatch(event);
}

void Window::framebufferSizeCallback(GLFWwindow* window, int width, int height)
{
    Window* self = windowFrom(window);
    if (self == nullptr || width <= 0 || height <= 0) {
        // Zero-area framebuffer: minimized or fully occluded. Keep the last
        // known drawable size and let the app skip rendering (M1-02).
        return;
    }
    self->m_framebufferWidth = static_cast<std::uint32_t>(width);
    self->m_framebufferHeight = static_cast<std::uint32_t>(height);
    FramebufferResizeEvent event(width, height);
    self->dispatch(event);
}

void Window::closeCallback(GLFWwindow* window)
{
    Window* self = windowFrom(window);
    if (self == nullptr) {
        return;
    }
    WindowCloseEvent event;
    self->dispatch(event);
    // A handled close event means a handler vetoed it (confirm dialog).
    if (!event.handled) {
        glfwSetWindowShouldClose(window, GLFW_TRUE);
    }
}

void Window::focusCallback(GLFWwindow* window, int focused)
{
    Window* self = windowFrom(window);
    if (self == nullptr) {
        return;
    }
    self->m_focused = focused != 0;
    if (self->m_focused) {
        WindowFocusEvent event;
        self->dispatch(event);
    } else {
        // A key held while the window loses focus would otherwise remain down
        // forever, because its release event goes to whoever has focus.
        self->m_input.reset();
        WindowLostFocusEvent event;
        self->dispatch(event);
    }
}

void Window::iconifyCallback(GLFWwindow* window, int iconified)
{
    Window* self = windowFrom(window);
    if (self == nullptr) {
        return;
    }
    self->m_minimized = iconified != 0;
    if (self->m_minimized) {
        WindowMinimizedEvent event;
        self->dispatch(event);
    } else {
        WindowRestoredEvent event;
        self->dispatch(event);
    }
}

void Window::keyCallback(GLFWwindow* window, int key, int scancode, int action, int mods)
{
    Window* self = windowFrom(window);
    if (self == nullptr) {
        return;
    }
    const Key translated = translateKey(key);
    const std::uint8_t modifiers = translateMods(mods);

    if (action == GLFW_PRESS) {
        self->m_input.onKeyPress(translated);
        KeyPressEvent event(translated, scancode, modifiers, false);
        self->dispatch(event);
    } else if (action == GLFW_REPEAT) {
        // Repeat events do not change held state; they are reported so text
        // and menu navigation can use them, and flagged so game actions that
        // want edge semantics can ignore them.
        KeyPressEvent event(translated, scancode, modifiers, true);
        self->dispatch(event);
    } else if (action == GLFW_RELEASE) {
        self->m_input.onKeyRelease(translated);
        KeyReleaseEvent event(translated, scancode, modifiers);
        self->dispatch(event);
    }
}

void Window::charCallback(GLFWwindow* window, unsigned int codepoint)
{
    Window* self = windowFrom(window);
    if (self == nullptr) {
        return;
    }
    self->m_input.onTextInput(codepoint);
    TextInputEvent event(codepoint);
    self->dispatch(event);
}

void Window::mouseButtonCallback(GLFWwindow* window, int button, int action, int /*mods*/)
{
    Window* self = windowFrom(window);
    if (self == nullptr) {
        return;
    }
    const MouseButton translated = mouseButtonFromNativeCode(button);
    if (action == GLFW_PRESS) {
        self->m_input.onMouseButtonPress(translated);
        MouseButtonPressEvent event(translated);
        self->dispatch(event);
    } else if (action == GLFW_RELEASE) {
        self->m_input.onMouseButtonRelease(translated);
        MouseButtonReleaseEvent event(translated);
        self->dispatch(event);
    }
}

void Window::cursorPosCallback(GLFWwindow* window, double xpos, double ypos)
{
    Window* self = windowFrom(window);
    if (self == nullptr) {
        return;
    }
    self->m_input.onMouseMove(xpos, ypos);
    MouseMoveEvent event(xpos, ypos);
    self->dispatch(event);
}

void Window::scrollCallback(GLFWwindow* window, double xoffset, double yoffset)
{
    Window* self = windowFrom(window);
    if (self == nullptr) {
        return;
    }
    self->m_input.onMouseScroll(xoffset, yoffset);
    MouseScrollEvent event(xoffset, yoffset);
    self->dispatch(event);
}

// --- Construction / destruction ---------------------------------------------
Window::Window(const Config& config)
    : m_title(config.title), m_width(config.width), m_height(config.height),
      m_framebufferWidth(config.width), m_framebufferHeight(config.height), m_vsync(config.vsync)
{
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, kContextVersionMajor);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, kContextVersionMinor);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    // D-02: OpenGL 4.6 Core on Linux & Windows x86-64 (macOS dropped at M3).
#ifndef NDEBUG
    if (config.debugContext) {
        glfwWindowHint(GLFW_OPENGL_DEBUG_CONTEXT, GLFW_TRUE);
    }
#endif
    glfwWindowHint(GLFW_RESIZABLE, config.resizable ? GLFW_TRUE : GLFW_FALSE);

    m_window = glfwCreateWindow(static_cast<int>(config.width), static_cast<int>(config.height),
                                m_title.c_str(), nullptr, nullptr);
    if (m_window == nullptr) {
        throw std::runtime_error("Window: glfwCreateWindow failed (see the "
                                 "window-library error above)");
    }

    // M1-01: make the context current *here*, before touching any GL state.
    // The previous code set the swap interval from the constructor while the
    // context was not yet current, so the interval silently never applied.
    glfwMakeContextCurrent(m_window);

    glfwSetWindowUserPointer(m_window, this);
    glfwSetWindowSizeCallback(m_window, sizeCallback);
    glfwSetFramebufferSizeCallback(m_window, framebufferSizeCallback);
    glfwSetWindowCloseCallback(m_window, closeCallback);
    glfwSetWindowFocusCallback(m_window, focusCallback);
    glfwSetWindowIconifyCallback(m_window, iconifyCallback);
    glfwSetKeyCallback(m_window, keyCallback);
    glfwSetCharCallback(m_window, charCallback);
    glfwSetMouseButtonCallback(m_window, mouseButtonCallback);
    glfwSetCursorPosCallback(m_window, cursorPosCallback);
    glfwSetScrollCallback(m_window, scrollCallback);

    // Query the real drawable size rather than assuming it matches the
    // requested window size; they differ on scaled displays.
    updateFramebufferSize();
    m_input.onMouseMove(0.0, 0.0);

    setVsync(m_vsync);

    GE_LOG_INFO("Window created: " << m_title << " (" << m_width << 'x' << m_height
                                   << ", framebuffer " << m_framebufferWidth << 'x'
                                   << m_framebufferHeight << ')');
}

Window::~Window()
{
    if (m_window == nullptr) {
        return;
    }

    // Release the context here, not in the caller: GL resources owned by the
    // application have already been destroyed by the time this runs, and a
    // subsequent window creation needs a clean current-context state.
    glfwMakeContextCurrent(nullptr);

    glfwSetWindowSizeCallback(m_window, nullptr);
    glfwSetFramebufferSizeCallback(m_window, nullptr);
    glfwSetWindowCloseCallback(m_window, nullptr);
    glfwSetWindowFocusCallback(m_window, nullptr);
    glfwSetWindowIconifyCallback(m_window, nullptr);
    glfwSetKeyCallback(m_window, nullptr);
    glfwSetCharCallback(m_window, nullptr);
    glfwSetMouseButtonCallback(m_window, nullptr);
    glfwSetCursorPosCallback(m_window, nullptr);
    glfwSetScrollCallback(m_window, nullptr);
    glfwSetWindowUserPointer(m_window, nullptr);

    glfwDestroyWindow(m_window);
    m_window = nullptr;
}

// --- Frame interface --------------------------------------------------------
void Window::pollEvents()
{
    glfwPollEvents();
    applyCaptureRequest();
}

void Window::waitEvents(double timeoutSeconds)
{
    glfwWaitEventsTimeout(timeoutSeconds > 0.0 ? timeoutSeconds : 0.0);
    applyCaptureRequest();
}

void Window::swapBuffers()
{
    if (m_window == nullptr) {
        return;
    }
    // Rendering into a zero-area drawable is meaningless and some drivers
    // stall on it while minimized.
    if (m_framebufferWidth == 0 || m_framebufferHeight == 0) {
        return;
    }
    glfwSwapBuffers(m_window);
}

bool Window::shouldClose() const
{
    return m_window != nullptr && glfwWindowShouldClose(m_window) != 0;
}

void Window::setTitle(const std::string& title)
{
    if (m_window != nullptr) {
        glfwSetWindowTitle(m_window, title.c_str());
    }
}

void Window::requestClose()
{
    if (m_window != nullptr) {
        glfwSetWindowShouldClose(m_window, GLFW_TRUE);
    }
}

void Window::setEventCallback(EventCallbackFn callback)
{
    m_eventCallback = std::move(callback);
}

bool Window::setVsync(bool enabled)
{
    const bool previous = m_vsync;
    glfwSwapInterval(enabled ? 1 : 0);
    m_vsync = enabled;
    return previous;
}

void Window::dispatch(Event& event)
{
    if (m_eventCallback) {
        m_eventCallback(event);
    }
}

void Window::applyCaptureRequest()
{
    const auto request = m_input.consumeCaptureRequest();
    if (!request.first || m_window == nullptr) {
        return;
    }
    const bool captured = request.second;
    glfwSetInputMode(m_window, GLFW_CURSOR, captured ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
    if (glfwRawMouseMotionSupported() == GLFW_TRUE) {
        // Raw motion bypasses pointer acceleration, which FPS aiming needs.
        // It is only valid while the cursor is disabled.
        glfwSetInputMode(m_window, GLFW_RAW_MOUSE_MOTION, captured ? GLFW_TRUE : GLFW_FALSE);
    }
    m_input.setCursorCaptured(captured);
}

void Window::updateFramebufferSize()
{
    int width = 0;
    int height = 0;
    glfwGetFramebufferSize(m_window, &width, &height);
    if (width > 0 && height > 0) {
        m_framebufferWidth = static_cast<std::uint32_t>(width);
        m_framebufferHeight = static_cast<std::uint32_t>(height);
    }
}

} // namespace ge
