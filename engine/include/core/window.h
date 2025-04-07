#pragma once
#include <GLFW/glfw3.h>
#include <string>
#include "core/events.h"

class Window {
public:
    using EventCallbackFn = std::function<void(Event&)>;

    Window(const std::string& title, uint32_t width, uint32_t height);
    ~Window();

    void update();
    void setEventCallback(const EventCallbackFn& callback);

    uint32_t getWidth() const { return m_Data.Width; }
    uint32_t getHeight() const { return m_Data.Height; }
    GLFWwindow* getNativeWindow() const { return m_Window; }

private:
    void init();
    void shutdown();

    GLFWwindow* m_Window;

    struct WindowData {
        std::string Title;
        uint32_t Width, Height;
        EventCallbackFn EventCallback;
    };

    WindowData m_Data;
};
