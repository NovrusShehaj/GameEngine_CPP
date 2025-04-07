#pragma once
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>

class Input {
public:
    static void init(GLFWwindow* window);

    static bool isKeyPressed(int keycode);
    static bool isMouseButtonPressed(int button);
    static glm::vec2 getMousePosition();

private:
    static GLFWwindow* s_Window;
};
