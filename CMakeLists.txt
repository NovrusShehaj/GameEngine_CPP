# 3.30: ozz-animation 0.17.0 (cmake/Dependencies.cmake) requires it.
cmake_minimum_required(VERSION 3.30)
project(GameEngine VERSION 0.4.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# No C++20 modules are used. With 3.30 policies (CMP0155) Ninja would scan
# every C++20 source for them, which slows the build and puts @<obj>.modmap
# arguments into compile_commands.json that exist only after a build; the
# clang-tidy job reads the database right after configuring.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# Windows packages build every program and DLL into one directory. vcpkg copies
# each dependency DLL next to every executable that uses it, and Windows
# resolution prefers that copy, so with a directory per target the same DLL
# resolves to several paths and the install stops ("Multiple conflicting paths
# found for glfw3.dll"). With one directory there is one copy, and programs in
# the build tree still find their DLLs. The preset sets the option as a cache
# variable before cmake/Packaging.cmake declares it.
if(WIN32 AND GAMEENGINE_BUNDLE_RUNTIME_DEPS)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
endif()

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(GAMEENGINE_BUILD_DEMO "Build the demo game" ON)
option(GAMEENGINE_BUILD_TESTS "Build the test suite" ON)
option(GAMEENGINE_BUILD_BENCHMARKS "Build the benchmark suite (ge_bench, M2-10)" ${PROJECT_IS_TOP_LEVEL})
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
include(cmake/Shipping.cmake)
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
if(UNIX AND NOT APPLE)
    set(CMAKE_INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
endif()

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
if(GAMEENGINE_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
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
    ai/behaviour_tree.h
    ai/navmesh.h
    animation/animation_player.h
    animation/skeleton.h
    assets/asset_database.h
    assets/asset_guid.h
    assets/asset_meta.h
    assets/asset_system.h
    assets/cooked_formats.h
    assets/pak_archive.h
    assets/sha256.h
    audio/audio.h
    audio/vehicle_audio.h
    core/Camera.h
    core/Scene.h
    core/Transform.h
    core/application.h
    core/asset_path.h
    core/atomic_file.h
    core/clock.h
    core/events.h
    core/frame_clock.h
    core/input.h
    core/input_mapping.h
    core/job_system.h
    core/json.h
    core/log.h
    core/memory.h
    core/window.h
    diagnostics/crash_handler.h
    diagnostics/performance.h
    ecs/Component.h
    ecs/ECSManager.h
    ecs/ECSManager.inl
    ecs/Entity.h
    ecs/System.h
    ecs/command_buffer.h
    ecs/component_pool.h
    ecs/scheduler.h
    ecs/view.h
    gameplay/ai.h
    gameplay/competitive_match.h
    gameplay/fps_bot.h
    gameplay/fps_map.h
    gameplay/fps_pawn.h
    gameplay/game_mode.h
    gameplay/game_module.h
    gameplay/gameplay_types.h
    gameplay/health.h
    gameplay/humanoid.h
    gameplay/mission.h
    gameplay/open_world_save.h
    gameplay/save_system.h
    gameplay/weapons.h
    net/client_bot.h
    net/demo.h
    net/fps_replication.h
    net/lag_compensation.h
    net/protocol.h
    net/replication.h
    net/security.h
    net/session.h
    net/simulation.h
    net/transport.h
    physics/character_controller.h
    physics/physics_layers.h
    physics/physics_world.h
    physics/vehicle.h
    render/clustered_lighting.h
    render/debug_draw.h
    render/environment_renderer.h
    render/frame_graph.h
    render/gpu_driven.h
    render/ibl_generator.h
    render/imgui_layer.h
    render/material.h
    render/mesh.h
    render/model_asset.h
    render/post_processor.h
    render/render_world.h
    render/scene_asset_binder.h
    render/scene_renderer.h
    render/screenshot.h
    render/shader_system.h
    render/shadow_renderer.h
    render/streaming.h
    render/terrain_renderer.h
    render/texture_compression.h
    rhi/rhi_command_list.h
    rhi/rhi_device.h
    rhi/rhi_resources.h
    rhi/rhi_types.h
    scene/behaviours.h
    scene/components.h
    scene/cooked_scene.h
    scene/model_instantiation.h
    scene/reflection.h
    scene/scene_document.h
    scene/scene_serializer.h
    scripting/lua_sandbox.h
    ui/game_ui.h
    ui/localization.h
    ui/rmlui_render_interface.h
    ui/shipping_settings.h
    world/environment.h
    world/foliage.h
    world/hlod.h
    world/origin.h
    world/population.h
    world/streaming_telemetry.h
    world/terrain.h
    world/terrain_tool.h
    world/world_map.h
    world/world_partition.h)

# The generated version header is public too (M8-01).
install(FILES "${GE_GENERATED_INCLUDE_DIR}/core/version.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/core" COMPONENT Development)

foreach(header IN LISTS GAMEENGINE_PUBLIC_HEADERS)
    get_filename_component(header_dir "${header}" DIRECTORY)
    install(FILES "engine/include/${header}"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/${header_dir}"
            COMPONENT Development)
endforeach()

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/GameEngineConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMinorVersion)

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

include(cmake/Packaging.cmake)
include(cmake/Documentation.cmake)
install(DIRECTORY examples/first_game DESTINATION ${CMAKE_INSTALL_DATADIR}/GameEngine/examples)
