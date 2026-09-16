# Engine static library.
#
# Explicit source lists (PR-01). No globs: new sources must be added here so
# the supported build surface stays deliberate.
#
# Unsupported experimental code is deliberately excluded from this build
# (PR-08): engine/src/graphics/deferred_renderer.cpp, post_processor.cpp,
# shawdow_map.cpp, ssr.cpp and pbr_material.cpp (with their headers) remain in
# the tree for future reference only. They do not compile or link today and are
# not part of the supported API.

set(GE_CORE_SOURCES
    src/core/log.cpp
    src/core/events.cpp
    src/core/window.cpp
    src/core/input.cpp
    src/core/Application.cpp
    src/core/Transform.cpp
    src/core/Camera.cpp
    src/core/Scene.cpp
)

set(GE_ECS_SOURCES
    src/ecs/ecs_manager.cpp
)

set(GE_GRAPHICS_SOURCES
    src/graphics/gl_loader.cpp
    src/graphics/Shader.cpp
    src/graphics/Texture2D.cpp
    src/graphics/VertexBuffer.cpp
    src/graphics/IndexBuffer.cpp
    src/graphics/VertexArray.cpp
    src/graphics/RenderCommand.cpp
    src/graphics/renderer.cpp
)

set(GE_RESOURCES_SOURCES
    src/resources/asset_manager.cpp
)

add_library(engine STATIC
    ${GE_CORE_SOURCES}
    ${GE_ECS_SOURCES}
    ${GE_GRAPHICS_SOURCES}
    ${GE_RESOURCES_SOURCES}
)
add_library(GameEngine::engine ALIAS engine)

target_include_directories(engine PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

# ---------------------------------------------------------------------------
# Dependencies (PR-13): explicit discovery with actionable failure messages.
# The GL loader is the engine's own self-contained loader (see gl_loader.h),
# so no external GL-loading package is needed.
# ---------------------------------------------------------------------------
find_package(OpenGL REQUIRED)
find_package(glfw3 3.3 QUIET)
if(NOT glfw3_FOUND)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(GLFW3 QUIET glfw3)
    endif()
endif()
if(NOT glfw3_FOUND AND NOT GLFW3_FOUND)
    message(FATAL_ERROR
        " GLFW3 was not found. Install the GLFW development package:\n"
        "   Debian/Ubuntu: sudo apt install libglfw3-dev\n"
        "   Fedora:        sudo dnf install glfw-devel\n"
        "   macOS:         brew install glfw\n"
        "   Windows:       set GLFW3_DIR to a GLFW CMake package or use vcpkg.")
endif()
find_package(glm QUIET)
if(NOT glm_FOUND)
    if(EXISTS /usr/include/glm/glm.hpp)
        # Header-only fallback for distros that ship glm without a CMake config.
        set(GLM_INCLUDE_DIR /usr/include)
    else()
        message(FATAL_ERROR
            " glm was not found. Install the GLM headers:\n"
            "   Debian/Ubuntu: sudo apt install libglm-dev\n"
            "   Fedora:        sudo dnf install glm-devel\n"
            "   macOS:         brew install glm\n"
            "   Windows:       vcpkg install glm, or vendor glm under third_party.")
    endif()
endif()

target_link_libraries(engine PUBLIC OpenGL::GL)

if(TARGET glfw)
    target_link_libraries(engine PUBLIC glfw)
elseif(TARGET glfw::glfw)
    target_link_libraries(engine PUBLIC glfw::glfw)
else()
    target_include_directories(engine SYSTEM PUBLIC ${GLFW3_INCLUDE_DIRS})
    target_link_libraries(engine PUBLIC ${GLFW3_LIBRARIES})
endif()

if(TARGET glm::glm)
    target_link_libraries(engine PUBLIC glm::glm)
elseif(GLM_INCLUDE_DIR)
    target_include_directories(engine SYSTEM PUBLIC ${GLM_INCLUDE_DIR})
else()
    target_link_libraries(engine PUBLIC glm)
endif()

# GL loader (PR-07/PR-13): the engine ships its own minimal, self-contained
# OpenGL 3.3 core function loader (src/graphics/gl_loader.cpp); no external
# loader dependency is required. glad can be substituted later if generated
# coverage beyond the engine's current entry points is needed.
