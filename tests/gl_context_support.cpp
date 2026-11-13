// tests/gl_context_support.cpp
// Implemented here rather than in the engine so the engine keeps no test hooks.
#include "gl_context_support.h"

#include "core/log.h"
#include "graphics/gl_loader.h"

#include <GLFW/glfw3.h>

#include <cstdio>

namespace ge_test
{

namespace
{
GLFWwindow* g_window = nullptr;
bool g_session = false;

void* procAddress(const char* name)
{
    return reinterpret_cast<void*>(glfwGetProcAddress(name));
}

void errorCallback(int code, const char* description)
{
    std::fprintf(stderr, "[gl] GLFW error %d: %s\n", code,
                 description != nullptr ? description : "unknown");
}
} // namespace

bool createContext()
{
    glfwSetErrorCallback(errorCallback);

    // Ask for the same 3.3 core context the engine requests (M1-08), so a
    // context that fails here would also fail in the demo.
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

    if (glfwInit() != GLFW_TRUE) {
        return false;
    }
    g_session = true;

    g_window = glfwCreateWindow(64, 64, "gl-context-tests", nullptr, nullptr);
    if (g_window == nullptr) {
        glfwTerminate();
        g_session = false;
        return false;
    }

    glfwMakeContextCurrent(g_window);
    if (!ge::gl::loadGL(procAddress)) {
        glfwDestroyWindow(g_window);
        g_window = nullptr;
        glfwTerminate();
        g_session = false;
        return false;
    }

    ge::Logger::init(ge::LogLevel::Info);
    return true;
}

void destroyContext()
{
    if (g_window != nullptr) {
        // The callbacks are detached before the window goes away: GLFW emits
        // events during destroy/terminate, and a callback that fires after the
        // session has been torn down is the source of the spurious
        // "library is not initialized" errors seen at shutdown.
        glfwSetWindowSizeCallback(g_window, nullptr);
        glfwSetFramebufferSizeCallback(g_window, nullptr);
        glfwSetWindowCloseCallback(g_window, nullptr);
        glfwSetKeyCallback(g_window, nullptr);
        glfwSetCharCallback(g_window, nullptr);
        glfwSetMouseButtonCallback(g_window, nullptr);
        glfwSetCursorPosCallback(g_window, nullptr);
        glfwSetScrollCallback(g_window, nullptr);
        glfwSetWindowFocusCallback(g_window, nullptr);

        glfwMakeContextCurrent(nullptr);
        glfwDestroyWindow(g_window);
        g_window = nullptr;
    }
    ge::gl::unloadGL();
    if (g_session) {
        glfwTerminate();
        g_session = false;
        glfwSetErrorCallback(nullptr);
    }
}

bool hasContext()
{
    return g_window != nullptr;
}

int runAll()
{
    return testfw::runAll();
}

std::uint32_t targetWidth()
{
    return 256;
}
std::uint32_t targetHeight()
{
    return 256;
}

} // namespace ge_test
