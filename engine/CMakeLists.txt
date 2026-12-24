# Engine static library.
#
# Explicit source lists. No globs: new sources must be added here so the
# supported build surface stays deliberate.
#
# GAMEENGINE_HEADLESS=ON (D-10) compiles the engine with no window, GLFW or
# OpenGL. That is the dedicated-server shape: gameplay, ECS and scene code must
# not depend on the renderer, and this target proves it by construction.

set(GE_CORE_SOURCES
    src/core/log.cpp
    src/core/events.cpp
    src/core/input.cpp
    src/core/Transform.cpp
    src/core/Camera.cpp
    src/core/Scene.cpp
    src/core/asset_path.cpp
    src/core/clock.cpp
)

set(GE_ECS_SOURCES
    src/ecs/ecs_manager.cpp
)

set(GE_RESOURCES_SOURCES
    src/resources/asset_manager.cpp
    src/resources/tga_decoder.cpp
)

set(GE_PLATFORM_SOURCES
    src/core/window.cpp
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

set(GE_APP_SOURCES
    src/core/Application.cpp
)

# Unsupported experimental code is deliberately excluded from this build
# (M2-01 deletes the files; until then they are not compiled and not
# installed): deferred_renderer.cpp, post_processor.cpp, shawdow_map.cpp,
# ssr.cpp and pbr_material.cpp.

if(GAMEENGINE_HEADLESS)
    # D-10: the dedicated-server shape. No window, no GL, no GLFW. The window,
    # input, application and graphics sources are excluded rather than stubbed,
    # so "no GL symbols in the binary" is true by construction instead of by
    # inspection. Tests then select only the CPU-labelled suites.
    add_library(engine STATIC
        ${GE_CORE_SOURCES}
        ${GE_ECS_SOURCES}
        ${GE_RESOURCES_SOURCES}
    )
    target_compile_definitions(engine PUBLIC GE_HEADLESS=1)
else()
    add_library(engine STATIC
        ${GE_CORE_SOURCES}
        ${GE_ECS_SOURCES}
        ${GE_RESOURCES_SOURCES}
        ${GE_PLATFORM_SOURCES}
        ${GE_GRAPHICS_SOURCES}
        ${GE_APP_SOURCES}
    )
    target_compile_definitions(engine PUBLIC GE_HEADLESS=0)
endif()

add_library(GameEngine::engine ALIAS engine)

target_include_directories(engine PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

set_target_properties(engine PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON)
target_compile_features(engine PUBLIC cxx_std_20)

gameengine_set_warnings(engine)

# ---------------------------------------------------------------------------
# Dependencies (M1-16/M2-01): explicit discovery with actionable messages.
# M1 keeps system GLFW/GLM; CPM pinning arrives with M2.
# ---------------------------------------------------------------------------
if(NOT GAMEENGINE_HEADLESS)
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
            "   Arch:          sudo pacman -S glfw\n"
            "   macOS:         brew install glfw\n"
            "   Windows:       set GLFW3_DIR to a GLFW CMake package or use vcpkg.")
    endif()
endif()

# glm is header-only and always required: core/Transform.h and core/Camera.h
# include it even in headless builds.
find_package(glm 0.9.9 QUIET)
if(NOT glm_FOUND AND NOT TARGET glm::glm)
    find_path(GLM_INCLUDE_DIR glm/glm.hpp
        HINTS ENV GLM_ROOT
        PATH_SUFFIXES include)
    if(NOT GLM_INCLUDE_DIR)
        message(FATAL_ERROR
            " glm was not found. Install the GLM headers:\n"
            "   Debian/Ubuntu: sudo apt install libglm-dev\n"
            "   Fedora:        sudo dnf install glm-devel\n"
            "   Arch:          sudo pacman -S glm\n"
            "   macOS:         brew install glm\n"
            "   Windows:       vcpkg install glm, or vendor glm under third_party.")
    endif()
endif()

if(NOT GAMEENGINE_HEADLESS)
    target_link_libraries(engine PUBLIC OpenGL::GL)

    if(TARGET glfw)
        target_link_libraries(engine PUBLIC glfw)
    elseif(TARGET glfw::glfw)
        target_link_libraries(engine PUBLIC glfw::glfw)
    else()
        target_include_directories(engine SYSTEM PUBLIC ${GLFW3_INCLUDE_DIRS})
        target_link_libraries(engine PUBLIC ${GLFW3_LIBRARIES})
    endif()
endif()

if(TARGET glm::glm)
    target_link_libraries(engine PUBLIC glm::glm)
else()
    target_include_directories(engine SYSTEM PUBLIC ${GLM_INCLUDE_DIR})
endif()

# GL loader (M1-09): the engine ships its own explicit OpenGL 3.3 core loader in
# src/graphics/gl_loader.cpp. D-04 replaces it with generated glad at M3, when
# the renderer needs several hundred entry points instead of ~45.
