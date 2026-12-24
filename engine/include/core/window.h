// engine/include/core/window.h
// Window: owns one native window and its GL context.
//
// M1-02 splits frame advancement into pollEvents() and swapBuffers() so the
// application controls ordering: poll -> clock -> fixed updates -> render ->
// swap. The old combined update() simulated before it polled, so input was
// always one frame stale and the vsync interval never applied.
//
// Non-copyable and non-movable: the native library stores a pointer to this
// object in its user-data slot.
#pragma once

#include "core/events.h"
#include "core/input.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct GLFWwindow;

namespace ge
{

class Window
{
public:
    using EventCallbackFn = std::function<void(Event&)>;

    struct Config {
        std::string title = "GameEngine";
        std::uint32_t width = 1280;
        std::uint32_t height = 720;
        bool vsync = true;
        bool resizable = true;
        // Requests a debug context and a KHR_debug callback where supported
        // (M1-09). Ignored for release builds by the caller.
        bool debugContext = false;
    };

    // Throws std::runtime_error on creation failure. Requires an active window
    // library session; Application owns init/terminate.
    explicit Window(const Config& config);
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    Window(Window&&) = delete;
    Window& operator=(Window&&) = delete;

    // --- Frame advancement (M1-02) ---------------------------------------
    // Drains native events and dispatches them to the registered listener.
    // Also applies any pending cursor-capture request.
    void pollEvents();
    // Like pollEvents(), but blocks until an event arrives or `timeoutSeconds`
    // passes. Used while the application is suspended, so the loop sleeps
    // instead of spinning a core.
    void waitEvents(double timeoutSeconds);
    // Presents the back buffer. No-op while the framebuffer has zero area.
    void swapBuffers();

    bool shouldClose() const;
    void requestClose();
    // Replaces the window title (UTF-8), e.g. to show a score.
    void setTitle(const std::string& title);

    void setEventCallback(EventCallbackFn callback);

    // Logical size, what a UI lays out against.
    std::uint32_t width() const
    {
        return m_width;
    }
    std::uint32_t height() const
    {
        return m_height;
    }
    // Drawable pixel size, what a viewport and camera aspect must use (M1-10).
    std::uint32_t framebufferWidth() const
    {
        return m_framebufferWidth;
    }
    std::uint32_t framebufferHeight() const
    {
        return m_framebufferHeight;
    }

    bool isFocused() const
    {
        return m_focused;
    }
    bool isMinimized() const
    {
        return m_minimized;
    }

    void* nativeHandle() const
    {
        return m_window;
    }

    // Input owned by this window. Valid for the window's lifetime.
    Input& input()
    {
        return m_input;
    }
    const Input& input() const
    {
        return m_input;
    }
    // Convenience: routes through Input's capture request.
    void setCursorCaptured(bool captured)
    {
        m_input.requestCursorCapture(captured);
    }

    // Returns the previous state. Applies immediately: the context is current
    // inside the constructor, so the interval takes effect for the first swap.
    bool setVsync(bool enabled);
    bool vsyncEnabled() const
    {
        return m_vsync;
    }

private:
    void dispatch(Event& event);
    void applyCaptureRequest();
    void updateFramebufferSize();

    static void sizeCallback(GLFWwindow* window, int width, int height);
    static void framebufferSizeCallback(GLFWwindow* window, int width, int height);
    static void closeCallback(GLFWwindow* window);
    static void focusCallback(GLFWwindow* window, int focused);
    static void iconifyCallback(GLFWwindow* window, int iconified);
    static void keyCallback(GLFWwindow* window, int key, int scancode, int action, int mods);
    static void charCallback(GLFWwindow* window, unsigned int codepoint);
    static void mouseButtonCallback(GLFWwindow* window, int button, int action, int mods);
    static void cursorPosCallback(GLFWwindow* window, double xpos, double ypos);
    static void scrollCallback(GLFWwindow* window, double xoffset, double yoffset);

    GLFWwindow* m_window = nullptr;
    std::string m_title;
    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    std::uint32_t m_framebufferWidth = 0;
    std::uint32_t m_framebufferHeight = 0;
    bool m_vsync = true;
    bool m_focused = true;
    bool m_minimized = false;
    EventCallbackFn m_eventCallback;
    Input m_input;
};

} // namespace ge
