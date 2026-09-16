// engine/src/core/window.cpp (PR-03/06/10)
#include "core/window.h"
#include "core/log.h"

#include <GLFW/glfw3.h>

#include <stdexcept>
#include <utility>

namespace ge {

// ---------------------------------------------------------------------------
// GLFW callbacks: static members so they can access private state through the
// window user pointer (which stores the owning Window; Window is non-movable,
// PR-06, so the pointer stays valid).
// ---------------------------------------------------------------------------
void Window::sizeCallback(GLFWwindow* window, int width, int height) {
    auto* self = static_cast<Window*>(glfwGetWindowUserPointer(window));
    if (self == nullptr) {
        return;
    }
    self->m_data.width = static_cast<std::uint32_t>(width);
    self->m_data.height = static_cast<std::uint32_t>(height);
    WindowResizeEvent event(width, height);
    self->dispatch(event);
}

void Window::closeCallback(GLFWwindow* window) {
    auto* self = static_cast<Window*>(glfwGetWindowUserPointer(window));
    if (self == nullptr) {
        return;
    }
    WindowCloseEvent event;
    self->dispatch(event);
    // Close is a request: an application may mark the event handled to veto.
    if (!event.handled) {
        glfwSetWindowShouldClose(window, 1);
    }
}

void Window::focusCallback(GLFWwindow* window, int focused) {
    auto* self = static_cast<Window*>(glfwGetWindowUserPointer(window));
    if (self == nullptr) {
        return;
    }
    if (focused != 0) {
        WindowFocusEvent event;
        self->dispatch(event);
    } else {
        WindowLostFocusEvent event;
        self->dispatch(event);
    }
}

void Window::keyCallback(GLFWwindow* window, int key, int scancode, int action, int mods) {
    auto* self = static_cast<Window*>(glfwGetWindowUserPointer(window));
    if (self == nullptr) {
        return;
    }
    if (action == GLFW_PRESS) {
        KeyPressEvent event(key, scancode, mods);
        self->dispatch(event);
    } else if (action == GLFW_RELEASE) {
        KeyReleaseEvent event(key, scancode, mods);
        self->dispatch(event);
    }
    // GLFW_REPEAT intentionally not mapped in M1; polling covers repeats.
}

void Window::mouseButtonCallback(GLFWwindow* window, int button, int action, int /*mods*/) {
    auto* self = static_cast<Window*>(glfwGetWindowUserPointer(window));
    if (self == nullptr) {
        return;
    }
    if (action == GLFW_PRESS) {
        MouseButtonPressEvent event(button);
        self->dispatch(event);
    } else if (action == GLFW_RELEASE) {
        MouseButtonReleaseEvent event(button);
        self->dispatch(event);
    }
}

void Window::cursorPosCallback(GLFWwindow* window, double xpos, double ypos) {
    auto* self = static_cast<Window*>(glfwGetWindowUserPointer(window));
    if (self == nullptr) {
        return;
    }
    MouseMoveEvent event(xpos, ypos);
    self->dispatch(event);
}

void Window::scrollCallback(GLFWwindow* window, double xoffset, double yoffset) {
    auto* self = static_cast<Window*>(glfwGetWindowUserPointer(window));
    if (self == nullptr) {
        return;
    }
    MouseScrollEvent event(xoffset, yoffset);
    self->dispatch(event);
}

// ---------------------------------------------------------------------------
// Construction / destruction
// ---------------------------------------------------------------------------
Window::Window(const std::string& title, std::uint32_t width, std::uint32_t height,
               bool vsync)
    : m_data{} {
    m_data.title = title;
    m_data.width = width;
    m_data.height = height;
    m_data.vsync = vsync;

    // Context hints are set immediately before creation. The GLFW session
    // itself is owned by Application (PR-03); glfwInit must already have
    // succeeded.
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
#endif

    m_window = glfwCreateWindow(static_cast<int>(width), static_cast<int>(height),
                                m_data.title.c_str(), nullptr, nullptr);
    if (m_window == nullptr) {
        throw std::runtime_error("Window: glfwCreateWindow failed");
    }

    glfwSetWindowUserPointer(m_window, this);

    // PR-10: events are delivered from GLFW callbacks to the registered
    // subscriber instead of only global polling.
    glfwSetWindowSizeCallback(m_window, sizeCallback);
    glfwSetWindowCloseCallback(m_window, closeCallback);
    glfwSetWindowFocusCallback(m_window, focusCallback);
    glfwSetKeyCallback(m_window, keyCallback);
    glfwSetMouseButtonCallback(m_window, mouseButtonCallback);
    glfwSetCursorPosCallback(m_window, cursorPosCallback);
    glfwSetScrollCallback(m_window, scrollCallback);

    setVsync(m_data.vsync);

    // Input polls this window; the instance is owned by Window and reset in
    // the destructor before the native window disappears (PR-03/PR-10).
    m_input.init(m_window);

    GE_LOG_INFO("Window created: " << m_data.title << " (" << m_data.width << 'x'
                                   << m_data.height << ')');
}

Window::~Window() {
    if (m_window != nullptr) {
        // Detach callbacks first so nothing fires during destruction, then
        // reset Input before the native window disappears (PR-03).
        glfwSetWindowSizeCallback(m_window, nullptr);
        glfwSetWindowCloseCallback(m_window, nullptr);
        glfwSetWindowFocusCallback(m_window, nullptr);
        glfwSetKeyCallback(m_window, nullptr);
        glfwSetMouseButtonCallback(m_window, nullptr);
        glfwSetCursorPosCallback(m_window, nullptr);
        glfwSetScrollCallback(m_window, nullptr);
        glfwSetWindowUserPointer(m_window, nullptr);
        m_input.shutdown();
        glfwDestroyWindow(m_window);
        m_window = nullptr;
    }
}

// ---------------------------------------------------------------------------
// Frame and event interface
// ---------------------------------------------------------------------------
void Window::update() {
    glfwPollEvents();
    glfwSwapBuffers(m_window);
}

bool Window::shouldClose() const {
    return glfwWindowShouldClose(m_window) != 0;
}

void Window::requestClose() { glfwSetWindowShouldClose(m_window, 1); }

void Window::setEventCallback(EventCallbackFn callback) {
    m_data.eventCallback = std::move(callback);
}

bool Window::setVsync(bool enabled) {
    glfwSwapInterval(enabled ? 1 : 0);
    bool previous = m_data.vsync;
    m_data.vsync = enabled;
    return previous;
}

void Window::dispatch(Event& event) {
    if (m_data.eventCallback) {
        m_data.eventCallback(event);
    }
}

} // namespace ge
