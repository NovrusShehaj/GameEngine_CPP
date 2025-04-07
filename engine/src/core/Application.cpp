#include "core/application.h"
#include "core/window.h"
#include "ecs/ecs_manager.h"
#include "core/log.h"

Application::Application() :
    m_window(1280, 720, "Game Engine") {
    // Initialize systems
    Logger::init();

    // Set OpenGL context settings
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress)) {
        LOG_ERROR("Failed to initialize GLAD");
    }

    // Enable depth testing
    glEnable(GL_DEPTH_TEST);
}

void Application::run() {
    float currentFrame = glfwGetTime();
    float lastFrame = currentFrame;

    while (!m_window.shouldClose()) {
        currentFrame = glfwGetTime();
        float deltaTime = currentFrame - lastFrame;
        lastFrame = currentFrame;

        update(deltaTime);
        render();

        m_window.swapBuffers();
        m_window.pollEvents();
    }
}
