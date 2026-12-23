# 3.30: ozz-animation 0.17.0 (cmake/Dependencies.cmake) requires it.
cmake_minimum_required(VERSION 3.30)
project(GameEngine VERSION 0.3.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# No C++20 modules are used. With 3.30 policies (CMP0155) Ninja would scan
# every C++20 source for them, which slows the build and puts @<obj>.modmap
# arguments into compile_commands.json that exist only after a build; the
# clang-tidy job reads the database right after configuring.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(GAMEENGINE_BUILD_DEMO "Build the demo game" ON)
option(GAMEENGINE_BUILD_TESTS "Build the test suite" ON)
option(GAMEENGINE_BUILD_TOOLS "Build offline tools such as gecook (M4-02)" ${PROJECT_IS_TOP_LEVEL})
option(GAMEENGINE_ENABLE_EDITOR "Build the editor (geeditor); implies GAMEENGINE_BUILD_TOOLS" OFF)
option(GAMEENGINE_WARNINGS_AS_ERRORS "Treat project warnings as errors" OFF)
option(GAMEENGINE_ENABLE_SANITIZERS
       "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(GAMEENGINE_HEADLESS
       "Build without window, GLFW or OpenGL (dedicated-server target, D-10)" OFF)
option(GAMEENGINE_BUILD_FUZZERS "Build libFuzzer targets (Clang only)" OFF)
option(GAMEENGINE_USE_SYSTEM_DEPS
       "Prefer system-installed dependencies before CPM fetch (D-08)" OFF)

# The editor (M4-05) is part of the tools build; GAMEENGINE_ENABLE_EDITOR is kept
# for configure-script compatibility and implies the tools.
if(GAMEENGINE_ENABLE_EDITOR)
    set(GAMEENGINE_BUILD_TOOLS ON CACHE BOOL "" FORCE)
endif()

if(GAMEENGINE_HEADLESS AND GAMEENGINE_BUILD_DEMO)
    message(STATUS
        "GAMEENGINE_HEADLESS=ON: the windowed demo is disabled (D-10).")
    set(GAMEENGINE_BUILD_DEMO OFF CACHE BOOL "" FORCE)
endif()

# ---------------------------------------------------------------------------
# Warnings, sanitizers, and pinned dependencies (M1-17, D-07, D-08)
# ---------------------------------------------------------------------------
include(cmake/ProjectOptions.cmake)
gameengine_configure_sanitizers()
gameengine_configure_standard()
include(cmake/Dependencies.cmake)

# ---------------------------------------------------------------------------
# Subdirectories
# ---------------------------------------------------------------------------
# Before the subdirectories: engine/CMakeLists.txt exports its headers as
# $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>, which is empty until this
# runs, so the installed package exported no include directory at all.
include(GNUInstallDirs)

add_subdirectory(engine)
if(GAMEENGINE_BUILD_TOOLS OR GAMEENGINE_BUILD_TESTS OR GAMEENGINE_BUILD_FUZZERS)
    add_subdirectory(tools)
endif()
# After tools: the capstone cooks its content with gecook.
add_subdirectory(games/capstone_fps)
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
# Install rules (M1-16, M3-01)
# ---------------------------------------------------------------------------
include(CMakePackageConfigHelpers)

install(TARGETS engine
        EXPORT GameEngineTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

# Explicit supported-header list: installed headers must compile on their own
# without third-party vendor headers or OpenGL headers.
set(GAMEENGINE_PUBLIC_HEADERS
    net/transport.h
    net/security.h
    net/protocol.h
    net/simulation.h
    net/replication.h
    net/fps_replication.h
    net/lag_compensation.h
    net/session.h
    net/client_bot.h
    net/demo.h
    gameplay/competitive_match.h
    gameplay/fps_bot.h
    gameplay/fps_map.h
    gameplay/fps_pawn.h
    gameplay/humanoid.h
    gameplay/gameplay_types.h
    gameplay/health.h
    gameplay/weapons.h
    gameplay/mission.h
    gameplay/open_world_save.h
    physics/physics_layers.h
    physics/physics_world.h
    physics/character_controller.h
    physics/vehicle.h
    audio/audio.h
    audio/vehicle_audio.h
    ai/navmesh.h
    ai/behaviour_tree.h
    assets/sha256.h
    assets/asset_guid.h
    assets/asset_meta.h
    assets/asset_database.h
    assets/cooked_formats.h
    assets/pak_archive.h
    assets/asset_system.h
    core/application.h
    core/json.h
    core/Camera.h
    core/clock.h
    core/events.h
    core/frame_clock.h
    core/input.h
    core/job_system.h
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
    scene/components.h
    scene/reflection.h
    scene/scene_document.h
    scene/scene_serializer.h
    scene/cooked_scene.h
    scene/model_instantiation.h
    scene/behaviours.h
    world/world_partition.h
    world/origin.h
    world/terrain.h
    world/terrain_tool.h
    world/environment.h
    world/hlod.h
    world/foliage.h
    world/population.h
    world/world_map.h
    world/streaming_telemetry.h
    rhi/rhi_types.h
    rhi/rhi_resources.h
    rhi/rhi_command_list.h
    rhi/rhi_device.h
    render/shader_system.h
    render/mesh.h
    render/material.h
    render/texture_compression.h
    render/model_asset.h
    render/scene_asset_binder.h
    render/frame_graph.h
    render/clustered_lighting.h
    render/shadow_renderer.h
    render/ibl_generator.h
    render/post_processor.h
    render/render_world.h
    render/scene_renderer.h
    render/debug_draw.h
    render/screenshot.h
    render/imgui_layer.h
    render/gpu_driven.h
    render/streaming.h
    render/terrain_renderer.h
    render/environment_renderer.h)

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

# A static library exports its PRIVATE link dependencies as $<LINK_ONLY:...>,
# so the package config must find every one of them for consumers. FreeType
# is one when RmlUi's font engine is compiled into the engine (M5-07).
if(TARGET Freetype::Freetype AND TARGET rmlui_core)
    set(GE_PACKAGE_NEEDS_FREETYPE TRUE)
else()
    set(GE_PACKAGE_NEEDS_FREETYPE FALSE)
endif()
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
