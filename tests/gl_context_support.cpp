// tests/gl_context_support.cpp
// Creates a hidden OpenGL 4.6 Core window and initializes `ge::rhi::IDevice`
// with `GLFW_INCLUDE_NONE` so zero GL headers or symbols appear in test code.
#include "gl_context_support.h"

#include "core/log.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <cstdio>
#include <memory>

namespace ge_test
{

namespace
{
GLFWwindow* g_window = nullptr;
bool g_session = false;
std::unique_ptr<ge::rhi::IDevice> g_device;

void* glProcAddress(const char* name)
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
    ge::Logger::init(ge::LogLevel::Info);
    glfwSetErrorCallback(errorCallback);

    if (glfwInit() != GLFW_TRUE) {
        return false;
    }
    g_session = true;

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_DEBUG_CONTEXT, GLFW_TRUE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

    g_window = glfwCreateWindow(256, 256, "gl46-rhi-tests", nullptr, nullptr);
    if (g_window == nullptr) {
        glfwTerminate();
        g_session = false;
        return false;
    }

    glfwMakeContextCurrent(g_window);

    try {
        ge::rhi::DeviceConfig cfg;
        cfg.enableDebugCallback = true;
        cfg.enableErrorChecking = false;
        g_device = ge::rhi::createGl46Device(glProcAddress, cfg);
    } catch (const std::exception& err) {
        std::fprintf(stderr, "[gl] failed to create GL 4.6 RHI device: %s\n", err.what());
        glfwMakeContextCurrent(nullptr);
        glfwDestroyWindow(g_window);
        g_window = nullptr;
        glfwTerminate();
        g_session = false;
        return false;
    }

    return true;
}

void destroyContext()
{
    g_device.reset();

    if (g_window != nullptr) {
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

    if (g_session) {
        glfwTerminate();
        g_session = false;
        glfwSetErrorCallback(nullptr);
    }
}

bool hasContext()
{
    return g_window != nullptr && g_device != nullptr;
}

ge::rhi::IDevice& device()
{
    return *g_device;
}

ge::rhi::ProcAddressFn procAddress()
{
    return glProcAddress;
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
