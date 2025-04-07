#include "core/window.h"
#include "core/input.h"

Window::Window(const std::string& title, uint32_t width, uint32_t height)
    : m_Data{title, width, height} {
    init();
}

Window::~Window() {
    shutdown();
}

void Window::init() {
    if (!glfwInit()) {
        throw std::runtime_error("Could not initialize GLFW!");
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    m_Window = glfwCreateWindow(m_Data.Width, m_Data.Height,
                               m_Data.Title.c_str(), nullptr, nullptr);
    if (!m_Window) {
        glfwTerminate();
        throw std::runtime_error("Failed to create GLFW window!");
    }

    glfwMakeContextCurrent(m_Window);
    glfwSetWindowUserPointer(m_Window, &m_Data);

    // Set GLFW callbacks
    glfwSetWindowSizeCallback(m_Window, [](GLFWwindow* window, int width, int height) {
        WindowData& data = *(WindowData*)glfwGetWindowUserPointer(window);
        data.Width = width;
        data.Height = height;

        WindowResizeEvent event(width, height);
        data.EventCallback(event);
    });

    // ... other GLFW callbacks (key, mouse, etc.)

    // Initialize input system
    Input::init(m_Window);
}

void Window::update() {
    glfwPollEvents();
    glfwSwapBuffers(m_Window);
}

void Window::shutdown() {
    glfwDestroyWindow(m_Window);
    glfwTerminate();
}
