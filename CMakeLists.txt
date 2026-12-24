cmake_minimum_required(VERSION 3.25)
project(GameEngine VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(GAMEENGINE_BUILD_DEMO "Build the demo game" ON)
option(GAMEENGINE_BUILD_TESTS "Build the test suite" ON)
option(GAMEENGINE_ENABLE_EDITOR "Build the editor (NOT IMPLEMENTED)" OFF)
option(GAMEENGINE_WARNINGS_AS_ERRORS "Treat project warnings as errors" OFF)
option(GAMEENGINE_ENABLE_SANITIZERS
       "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(GAMEENGINE_HEADLESS
       "Build without window, GLFW or OpenGL (dedicated-server target, D-10)" OFF)
option(GAMEENGINE_BUILD_FUZZERS "Build libFuzzer targets (Clang only)" OFF)

# The editor has no entry point or implementation yet. Refuse explicitly rather
# than configure a broken target (M1-01 boundary).
if(GAMEENGINE_ENABLE_EDITOR)
    message(FATAL_ERROR
        " GAMEENGINE_ENABLE_EDITOR is ON but the editor is not implemented.\n"
        " There is no editor entry point (editor/main.cpp) or editor target in this\n"
        " repository yet. Turn GAMEENGINE_ENABLE_EDITOR off, or contribute the editor\n"
        " first. This diagnostic is deterministic by design.")
endif()

if(GAMEENGINE_HEADLESS AND GAMEENGINE_BUILD_DEMO)
    message(STATUS
        "GAMEENGINE_HEADLESS=ON: the windowed demo is disabled (D-10).")
    set(GAMEENGINE_BUILD_DEMO OFF CACHE BOOL "" FORCE)
endif()

# ---------------------------------------------------------------------------
# Warnings and sanitizers (M1-17)
# ---------------------------------------------------------------------------
include(cmake/ProjectOptions.cmake)
gameengine_configure_sanitizers()
gameengine_configure_standard()

# ---------------------------------------------------------------------------
# Subdirectories
# ---------------------------------------------------------------------------
# Before the subdirectories: engine/CMakeLists.txt exports its headers as
# $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>, which is empty until this
# runs, so the installed package exported no include directory at all.
include(GNUInstallDirs)

add_subdirectory(engine)
if(GAMEENGINE_BUILD_DEMO)
    add_subdirectory(games)
endif()
if(GAMEENGINE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
if(GAMEENGINE_BUILD_FUZZERS)
    add_subdirectory(fuzz)
endif()

# ---------------------------------------------------------------------------
# Install rules (M1-16)
# ---------------------------------------------------------------------------
include(CMakePackageConfigHelpers)

install(TARGETS engine
        EXPORT GameEngineTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

# Explicit supported-header list: installed headers must compile on their own.
# A directory-wide glob would install unsupported experimental headers
# (deferred_renderer.h, ssr.h, ...) and would silently omit .inl files such as
# ecs/ECSManager.inl that ECSManager.h needs.
#
# Each subdirectory keeps its path in the install tree, because public headers
# include each other by qualified path ("core/log.h"), not by bare file name.
set(GAMEENGINE_PUBLIC_HEADERS
    core/application.h
    core/Camera.h
    core/clock.h
    core/events.h
    core/frame_clock.h
    core/input.h
    core/log.h
    core/Scene.h
    core/Transform.h
    core/window.h
    core/asset_path.h
    ecs/Component.h
    ecs/component_pool.h
    ecs/ECSManager.h
    ecs/ECSManager.inl
    ecs/Entity.h
    ecs/System.h
    graphics/gl_enums.h
    graphics/gl_loader.h
    graphics/IndexBuffer.h
    graphics/RenderCommand.h
    graphics/renderer.h
    graphics/Shader.h
    graphics/Texture2D.h
    graphics/VertexArray.h
    graphics/VertexBuffer.h
    resources/asset_manager.h)

foreach(header IN LISTS GAMEENGINE_PUBLIC_HEADERS)
    get_filename_component(header_dir "${header}" DIRECTORY)
    install(FILES "engine/include/${header}"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/${header_dir}"
            COMPONENT Development)
endforeach()

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/GameEngineConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
    ARCH_INDEPENDENT)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GameEngineConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/GameEngineConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/GameEngine
    NO_SET_AND_CHECK_MACRO
    NO_CHECK_REQUIRED_COMPONENTS_MACRO)

install(EXPORT GameEngineTargets
        NAMESPACE GameEngine::
        FILE GameEngineTargets.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/GameEngine)
install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/GameEngineConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/GameEngineConfigVersion.cmake"
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/GameEngine)
