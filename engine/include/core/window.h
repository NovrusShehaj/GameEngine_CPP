// engine/include/core/window.h
// Window (PR-02/03/06/10): owns one GLFWwindow. Non-copyable and non-movable
// because GLFW user data points into this object and the GLFW session is owned
// by Application (see core/application.h). Creating a Window requires a live
// GLFW session; Application guarantees that ordering.
#pragma once

#include "core/events.h"
#include "core/input.h"

#include <cstdint>
#include <functional>
#include <string>

struct GLFWwindow;

namespace ge {

class Window {
public:
    using EventCallbackFn = std::function<void(Event&)>;

    // Throws std::runtime_error on creation failure. Requires an active GLFW
    // session (Application owns init/terminate).
    Window(const std::string& title, std::uint32_t width, std::uint32_t height,
           bool vsync = true);
    ~Window();

    // Non-copyable and non-movable (PR-06): GLFW user data points into this
    // object; moving would invalidate the registered pointer.
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    Window(Window&&) = delete;
    Window& operator=(Window&&) = delete;

    // Poll events, then swap. Call once per frame from Application::run.
    void update();

    bool shouldClose() const;
    void requestClose();

    void setEventCallback(EventCallbackFn callback);

    std::uint32_t getWidth() const { return m_data.width; }
    std::uint32_t getHeight() const { return m_data.height; }
    GLFWwindow* getNativeWindow() const { return m_window; }

    // Owned polling input service for this window (PR-10). Valid while the
    // Window exists; safe to query every frame.
    Input& input() { return m_input; }
    const Input& input() const { return m_input; }

    // Returns the previously set state. Requires a current GL context to take
    // effect at the next swap (standard GLFW behavior).
    bool setVsync(bool enabled);

private:
    struct WindowData {
        std::string title;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        bool vsync = true;
        EventCallbackFn eventCallback;
    };

    // Dispatches an event to the registered subscriber.
    void dispatch(Event& event);

    // GLFW callback entry points: private static member functions so they
    // can access private state, retrieved via the window user pointer.
    static void sizeCallback(GLFWwindow* window, int width, int height);
    static void closeCallback(GLFWwindow* window);
    static void focusCallback(GLFWwindow* window, int focused);
    static void keyCallback(GLFWwindow* window, int key, int scancode, int action, int mods);
    static void mouseButtonCallback(GLFWwindow* window, int button, int action, int mods);
    static void cursorPosCallback(GLFWwindow* window, double xpos, double ypos);
    static void scrollCallback(GLFWwindow* window, double xoffset, double yoffset);

    GLFWwindow* m_window = nullptr;
    WindowData m_data;
    Input m_input;
};

} // namespace ge
