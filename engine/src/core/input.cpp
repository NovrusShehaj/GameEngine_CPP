// engine/src/core/input.cpp (PR-10)
#include "core/input.h"

#include <GLFW/glfw3.h>

namespace ge {

void Input::init(void* nativeWindowHandle) {
    if (m_window != nullptr) {
        return; // already attached; keep current attachment
    }
    m_window = nativeWindowHandle;
}

void Input::shutdown() {
    m_window = nullptr;
}

bool Input::isKeyPressed(std::uint32_t keycode) const {
    if (m_window == nullptr) {
        return false;
    }
    auto* window = static_cast<GLFWwindow*>(m_window);
    return glfwGetKey(window, static_cast<int>(keycode)) == GLFW_PRESS;
}

bool Input::isMouseButtonPressed(std::uint32_t button) const {
    if (m_window == nullptr) {
        return false;
    }
    auto* window = static_cast<GLFWwindow*>(m_window);
    return glfwGetMouseButton(window, static_cast<int>(button)) == GLFW_PRESS;
}

std::pair<float, float> Input::getMousePosition() const {
    if (m_window == nullptr) {
        return {0.0f, 0.0f};
    }
    auto* window = static_cast<GLFWwindow*>(m_window);
    double xpos = 0.0;
    double ypos = 0.0;
    glfwGetCursorPos(window, &xpos, &ypos);
    return {static_cast<float>(xpos), static_cast<float>(ypos)};
}

} // namespace ge
