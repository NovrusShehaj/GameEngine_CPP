# Engine static library (M3-01..M3-09, M4-01, M4-02).
#
# Layering invariants (enforced by CI symbol & include checks):
#  - `core`, `ecs`, and `assets` depend on neither GLFW nor OpenGL.
#  - `GAMEENGINE_HEADLESS=ON` (D-10) omits platform, GL46 RHI, and render
#    sources so the dedicated-server archive contains zero GL or window symbols.
#  - `src/rhi/gl46/` (plus generated `glad.c`) is the ONLY code in the engine
#    permitted to include OpenGL headers or reference `gl*` symbols.

set(GE_CORE_SOURCES
    src/diagnostics/performance.cpp
    src/diagnostics/crash_handler.cpp
    src/diagnostics/thread_signal_stack.cpp
    src/core/version.cpp
    src/scripting/lua_sandbox.cpp
    src/ui/shipping_settings.cpp
    src/core/atomic_file.cpp
    src/core/log.cpp
    src/core/events.cpp
    src/core/input.cpp
    src/core/input_mapping.cpp
    src/core/Transform.cpp
    src/core/Camera.cpp
    src/core/Scene.cpp
    src/core/asset_path.cpp
    src/core/clock.cpp
    src/core/job_system.cpp
    src/core/memory.cpp
    src/core/json.cpp
)

set(GE_SCENE_SOURCES
    src/scene/reflection.cpp
    src/scene/scene_document.cpp
    src/scene/scene_serializer.cpp
    src/scene/cooked_scene.cpp
    src/scene/model_instantiation.cpp
    src/scene/behaviours.cpp
)

# M7 open-world CPU systems. These compile in headless builds too: a dedicated
# server streams cells, simulates terrain, population and traffic without a
# renderer (D-10).
set(GE_WORLD_SOURCES
    src/world/world_partition.cpp
    src/world/origin.cpp
    src/world/terrain.cpp
    src/world/terrain_tool.cpp
    src/world/environment.cpp
    src/world/hlod.cpp
    src/world/foliage.cpp
    src/world/population.cpp
    src/world/world_map.cpp
    src/world/streaming_telemetry.cpp
)

set(GE_ECS_SOURCES
    src/ecs/ecs_manager.cpp
    src/ecs/scheduler.cpp
)

set(GE_ASSETS_SOURCES
    src/assets/sha256.cpp
    src/assets/asset_guid.cpp
    src/assets/asset_meta.cpp
    src/assets/asset_database.cpp
    src/assets/cooked_formats.cpp
    src/assets/pak_archive.cpp
    src/assets/asset_system.cpp
)

# M5-01: Jolt-backed physics. Compiled in both windowed and headless builds:
# the dedicated server simulates the same world (D-10).
# M5-04: ozz-backed skeletal animation runtime. R5-01 adds the cooked-payload
# builders, which run ozz's runtime archive loaders rather than its offline
# builders (those stay in tools/importers, D-12).
set(GE_ANIMATION_SOURCES
    src/animation/skeleton.cpp
    src/animation/animation_player.cpp
    src/animation/animation_cooked.cpp
)

# M5-08: gameplay framework. Compiled headless too: a dedicated server runs the
# same game mode, weapons, damage and AI (D-10).
set(GE_GAMEPLAY_SOURCES
    src/gameplay/gameplay_types.cpp
    src/gameplay/health.cpp
    src/gameplay/weapons.cpp
    src/gameplay/ai.cpp
    src/gameplay/game_mode.cpp
    src/gameplay/game_module.cpp
    src/gameplay/save_system.cpp
    src/gameplay/mission.cpp
    src/gameplay/open_world_save.cpp
)

# M5-05: audio mixer. The backend is abstracted, so this compiles headless too.
set(GE_AUDIO_SOURCES
    src/audio/audio.cpp
    src/audio/vehicle_audio.cpp
)

set(GE_PHYSICS_SOURCES
    src/physics/physics_layers.cpp
    src/physics/physics_world.cpp
    src/physics/character_controller.cpp
    src/physics/vehicle.cpp
)

# M7-08 navigation and behaviour trees. Compiled headless: the dedicated
# server runs the same agents and paths.
set(GE_AI_SOURCES
    src/ai/navmesh.cpp
    src/ai/behaviour_tree.cpp
)

# Recast/Detour are vendored as a private OBJECT library, like Jolt and ozz, so
# their CMake targets never enter the installed export set.
if(GE_RECAST_SOURCE_DIR)
    file(GLOB GE_RECAST_SOURCES "${GE_RECAST_SOURCE_DIR}/Recast/Source/*.cpp")
    file(GLOB GE_DETOUR_SOURCES "${GE_RECAST_SOURCE_DIR}/Detour/Source/*.cpp")
    add_library(ge_recast_objs OBJECT ${GE_RECAST_SOURCES} ${GE_DETOUR_SOURCES})
    target_include_directories(ge_recast_objs SYSTEM PRIVATE
        "${GE_RECAST_SOURCE_DIR}/Recast/Include"
        "${GE_RECAST_SOURCE_DIR}/Detour/Include")
    set_target_properties(ge_recast_objs PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        C_CLANG_TIDY ""
        CXX_CLANG_TIDY "")
    if(NOT MSVC)
        target_compile_options(ge_recast_objs PRIVATE -w)
    endif()
endif()

# M8-07: Lua 5.4 for sandboxed mods. Only the core and the libraries the
# sandbox exposes (base, string, table, math, utf8) are compiled; io, os,
# package, debug and coroutine are not built at all. Compiled as C++ so script
# errors unwind with exceptions through the engine's C++ frames.
if(GE_LUA_SOURCE_DIR)
    set(_ge_lua_files lapi lcode lctype ldebug ldo ldump lfunc lgc llex lmem lobject lopcodes
        lparser lstate lstring ltable ltm lundump lvm lzio lauxlib lbaselib lstrlib ltablib
        lmathlib lutf8lib)
    set(GE_LUA_SOURCES "")
    foreach(_f IN LISTS _ge_lua_files)
        list(APPEND GE_LUA_SOURCES "${GE_LUA_SOURCE_DIR}/${_f}.c")
    endforeach()
    set_source_files_properties(${GE_LUA_SOURCES} PROPERTIES LANGUAGE CXX)
    add_library(ge_lua_objs OBJECT ${GE_LUA_SOURCES})
    target_include_directories(ge_lua_objs SYSTEM PRIVATE "${GE_LUA_SOURCE_DIR}")
    set_target_properties(ge_lua_objs PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        LINKER_LANGUAGE CXX
        C_CLANG_TIDY ""
        CXX_CLANG_TIDY "")
    if(MSVC)
        target_compile_options(ge_lua_objs PRIVATE /w /TP)
    else()
        target_compile_options(ge_lua_objs PRIVATE -w)
    endif()
endif()

set(GE_PLATFORM_SOURCES
    src/core/window.cpp
    src/core/Application.cpp
)

set(GE_RHI_SOURCES
    src/rhi/mock_device.cpp
    src/rhi/gl46/gl46_device.cpp
)

# M5-07: game UI. RmlUi needs a GPU and a window, so this is windowed-only
# (D-10): a dedicated server has neither and never constructs a GameUI.
set(GE_UI_SOURCES
    src/ui/localization.cpp
    src/ui/rmlui_render_interface.cpp
    src/ui/game_ui.cpp
)

set(GE_RENDER_SOURCES
    src/render/shader_system.cpp
    src/render/mesh.cpp
    src/render/material.cpp
    src/render/texture_compression.cpp
    src/render/model_asset.cpp
    src/render/scene_asset_binder.cpp
    src/render/frame_graph.cpp
    src/render/clustered_lighting.cpp
    src/render/shadow_renderer.cpp
    src/render/ibl_generator.cpp
    src/render/post_processor.cpp
    src/render/render_world.cpp
    src/render/scene_renderer.cpp
    src/render/debug_draw.cpp
    src/render/screenshot.cpp
    src/render/imgui_layer.cpp
    src/render/particles.cpp
    src/render/effects.cpp
    src/render/gpu_driven.cpp
    src/render/streaming.cpp
    src/render/terrain_renderer.cpp
    src/render/environment_renderer.cpp
)

# Meshoptimizer private OBJECT library (used in both headless and full builds)
if(GE_MESHOPTIMIZER_SOURCE_DIR)
    add_library(ge_meshopt_objs OBJECT
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/allocator.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/clusterizer.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/indexanalyzer.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/indexcodec.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/indexgenerator.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/overdrawoptimizer.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/partition.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/quantization.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/rasterizer.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/simplifier.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/spatialorder.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/stripifier.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/vcacheoptimizer.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/vertexcodec.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/vertexfilter.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/vfetchoptimizer.cpp"
    )
    target_include_directories(ge_meshopt_objs SYSTEM PRIVATE "${GE_MESHOPTIMIZER_SOURCE_DIR}/src")
    set_target_properties(ge_meshopt_objs PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        POSITION_INDEPENDENT_CODE ON
        C_CLANG_TIDY ""
        CXX_CLANG_TIDY "")
    if(NOT MSVC)
        target_compile_options(ge_meshopt_objs PRIVATE -w)
    endif()
endif()

if(GAMEENGINE_HEADLESS)
    add_library(engine STATIC
        ${GE_CORE_SOURCES}
        ${GE_ECS_SOURCES}
        ${GE_SCENE_SOURCES}
        ${GE_ASSETS_SOURCES}
        ${GE_WORLD_SOURCES}
        ${GE_PHYSICS_SOURCES}
        ${GE_AI_SOURCES}
        ${GE_ANIMATION_SOURCES}
        ${GE_AUDIO_SOURCES}
        ${GE_GAMEPLAY_SOURCES}
        src/rhi/mock_device.cpp
        $<$<BOOL:${GE_MESHOPTIMIZER_SOURCE_DIR}>:$<TARGET_OBJECTS:ge_meshopt_objs>>
        $<$<BOOL:${GE_RECAST_SOURCE_DIR}>:$<TARGET_OBJECTS:ge_recast_objs>>
        $<$<BOOL:${GE_LUA_SOURCE_DIR}>:$<TARGET_OBJECTS:ge_lua_objs>>
    )
    target_compile_definitions(engine PUBLIC GE_HEADLESS=1)
else()
    add_library(ge_glad_obj OBJECT
        src/rhi/gl46/glad/glad.c
    )
    target_include_directories(ge_glad_obj PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/gl46/glad"
    )
    set_target_properties(ge_glad_obj PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        C_CLANG_TIDY ""
        CXX_CLANG_TIDY "")
    if(NOT MSVC)
        target_compile_options(ge_glad_obj PRIVATE -w)
    endif()

    # Runtime vendor code only. Source-format parsers (fastgltf + simdjson +
    # simdutf, Basis Universal + zstd, stb_image) live in tools/importers and
    # are never linked into libengine (D-12, M4-07; enforced by the
    # runtime_parser_isolation test). stb_image_write stays for screenshots.
    set(GE_VENDOR_SOURCES
        src/third_party/stb_write_impl.cpp
        "${imgui_SOURCE_DIR}/imgui.cpp"
        "${imgui_SOURCE_DIR}/imgui_draw.cpp"
        "${imgui_SOURCE_DIR}/imgui_tables.cpp"
        "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
        "${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp"
    )
    if(GE_MIKKTSPACE_SOURCE_DIR)
        list(APPEND GE_VENDOR_SOURCES "${GE_MIKKTSPACE_SOURCE_DIR}/mikktspace.c")
        if(GAMEENGINE_ENABLE_SANITIZERS AND NOT MSVC)
            set_source_files_properties("${GE_MIKKTSPACE_SOURCE_DIR}/mikktspace.c"
                PROPERTIES COMPILE_OPTIONS "-fno-sanitize=shift")
        endif()
    endif()

    add_library(ge_vendor_objs OBJECT ${GE_VENDOR_SOURCES})
    set_target_properties(ge_vendor_objs PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        POSITION_INDEPENDENT_CODE ON
        C_CLANG_TIDY ""
        CXX_CLANG_TIDY "")

    target_include_directories(ge_vendor_objs SYSTEM PRIVATE
        "${GE_STB_INCLUDE_DIR}"
        "${imgui_SOURCE_DIR}"
        "${imgui_SOURCE_DIR}/backends"
    )
    if(GE_MIKKTSPACE_SOURCE_DIR)
        target_include_directories(ge_vendor_objs SYSTEM PRIVATE "${GE_MIKKTSPACE_SOURCE_DIR}")
    elseif(GE_MIKKTSPACE_INCLUDE_DIR)
        target_include_directories(ge_vendor_objs SYSTEM PRIVATE "${GE_MIKKTSPACE_INCLUDE_DIR}")
    endif()

    if(TARGET glfw)
        target_link_libraries(ge_vendor_objs PRIVATE glfw)
    elseif(TARGET glfw::glfw)
        target_link_libraries(ge_vendor_objs PRIVATE glfw::glfw)
    else()
        target_include_directories(ge_vendor_objs SYSTEM PRIVATE ${GLFW3_INCLUDE_DIRS})
    endif()

    target_compile_definitions(ge_vendor_objs PRIVATE
        GLFW_INCLUDE_NONE=1
        IMGUI_DISABLE_OBSOLETE_FUNCTIONS=1
    )
    if(NOT MSVC)
        target_compile_options(ge_vendor_objs PRIVATE -w)
    endif()

    add_library(engine STATIC
        ${GE_CORE_SOURCES}
        ${GE_ECS_SOURCES}
        ${GE_SCENE_SOURCES}
        ${GE_ASSETS_SOURCES}
        ${GE_WORLD_SOURCES}
        ${GE_PHYSICS_SOURCES}
        ${GE_AI_SOURCES}
        ${GE_ANIMATION_SOURCES}
        ${GE_AUDIO_SOURCES}
        ${GE_GAMEPLAY_SOURCES}
        ${GE_PLATFORM_SOURCES}
        ${GE_RHI_SOURCES}
        ${GE_RENDER_SOURCES}
        ${GE_UI_SOURCES}
        $<TARGET_OBJECTS:ge_glad_obj>
        $<TARGET_OBJECTS:ge_vendor_objs>
        $<$<BOOL:${GE_MESHOPTIMIZER_SOURCE_DIR}>:$<TARGET_OBJECTS:ge_meshopt_objs>>
        $<$<BOOL:${GE_RECAST_SOURCE_DIR}>:$<TARGET_OBJECTS:ge_recast_objs>>
        $<$<BOOL:${GE_LUA_SOURCE_DIR}>:$<TARGET_OBJECTS:ge_lua_objs>>
    )
    target_compile_definitions(engine PUBLIC GE_HEADLESS=0)
    target_compile_definitions(engine PRIVATE
        IMGUI_DISABLE_OBSOLETE_FUNCTIONS=1
    )

    target_include_directories(engine PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/gl46"
    )
    target_include_directories(engine SYSTEM PRIVATE
        "${GE_STB_INCLUDE_DIR}"
        "${imgui_SOURCE_DIR}"
        "${imgui_SOURCE_DIR}/backends"
    )
    if(GE_MIKKTSPACE_SOURCE_DIR)
        target_include_directories(engine SYSTEM PRIVATE "${GE_MIKKTSPACE_SOURCE_DIR}")
    elseif(GE_MIKKTSPACE_INCLUDE_DIR)
        target_include_directories(engine SYSTEM PRIVATE "${GE_MIKKTSPACE_INCLUDE_DIR}")
        target_link_libraries(engine PRIVATE mikktspace)
    endif()
endif()

if(GE_RECAST_SOURCE_DIR)
    target_include_directories(engine SYSTEM PRIVATE
        "${GE_RECAST_SOURCE_DIR}/Recast/Include"
        "${GE_RECAST_SOURCE_DIR}/Detour/Include")
endif()
if(GE_LUA_SOURCE_DIR)
    target_include_directories(engine SYSTEM PRIVATE "${GE_LUA_SOURCE_DIR}")
endif()

if(GE_MESHOPTIMIZER_SOURCE_DIR)
    target_include_directories(engine SYSTEM PRIVATE "${GE_MESHOPTIMIZER_SOURCE_DIR}/src")
elseif(GE_MESHOPTIMIZER_INCLUDE_DIR)
    target_include_directories(engine SYSTEM PRIVATE "${GE_MESHOPTIMIZER_INCLUDE_DIR}")
    target_link_libraries(engine PRIVATE meshoptimizer)
endif()

add_library(GameEngine::engine ALIAS engine)

# Jolt is folded into libengine as object files, exactly like the other vendor
# code (meshoptimizer, glad, ImGui). Linking it as a library, even PRIVATE,
# would drag the `Jolt` target into the installed export set and break
# `install(EXPORT GameEngineTargets)` for every consumer.
# ozz is folded in the same way as Jolt: as object files, so the vendored
# targets never enter the installed export set.
foreach(_ozz_target ozz_base ozz_geometry ozz_animation)
    if(TARGET ${_ozz_target})
        target_sources(engine PRIVATE $<TARGET_OBJECTS:${_ozz_target}>)
        target_include_directories(engine SYSTEM PRIVATE
            $<TARGET_PROPERTY:${_ozz_target},INTERFACE_INCLUDE_DIRECTORIES>)
        target_compile_definitions(engine PRIVATE
            $<TARGET_PROPERTY:${_ozz_target},INTERFACE_COMPILE_DEFINITIONS>)
    endif()
endforeach()

# RmlUi is folded in as object files too, for the same export-set reason.
if(TARGET rmlui_core)
    target_sources(engine PRIVATE $<TARGET_OBJECTS:rmlui_core>)
    # The include path is added directly rather than through the target's
    # INTERFACE_INCLUDE_DIRECTORIES: RmlUi declares it as a BUILD_INTERFACE
    # generator expression, which does not resolve when read back through
    # $<TARGET_PROPERTY:...>.
    target_include_directories(engine SYSTEM PRIVATE "${GE_RMLUI_SOURCE_DIR}/Include")
    # And RmlUi's own compile definitions, as the tests that include its
    # headers already take them. RMLUI_STATIC_LIB is one: without it RmlUi's
    # headers declare every API __declspec(dllimport) on Windows, and the
    # engine's calls into the folded-in objects do not link (LNK2001
    # __imp_Rml::...). Others change RmlUi's ABI, so they must match too.
    target_compile_definitions(engine PRIVATE
        $<TARGET_PROPERTY:rmlui_core,INTERFACE_COMPILE_DEFINITIONS>)
    # RmlUi's FreeType font engine is compiled into rmlui_core, so the engine
    # needs the FreeType library at link time. For a static library, PRIVATE
    # still exports it as $<LINK_ONLY:Freetype::Freetype>; GameEngineConfig
    # therefore finds FreeType for consumers (GE_PACKAGE_NEEDS_FREETYPE).
    if(TARGET Freetype::Freetype)
        target_link_libraries(engine PRIVATE Freetype::Freetype)
    endif()
endif()

if(TARGET Jolt)
    target_sources(engine PRIVATE $<TARGET_OBJECTS:Jolt>)
    # SYSTEM: Jolt's own headers use old-style casts and narrowing conversions
    # that this project's -Werror would otherwise reject. The warning flags
    # belong to our code, not to vendored middleware.
    target_include_directories(engine SYSTEM PRIVATE
        $<TARGET_PROPERTY:Jolt,INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_definitions(engine PRIVATE $<TARGET_PROPERTY:Jolt,INTERFACE_COMPILE_DEFINITIONS>)
endif()

# M8-01: core/version.h is generated from the project version.
set(GE_GENERATED_INCLUDE_DIR "${PROJECT_BINARY_DIR}/generated/include")
configure_file("${PROJECT_SOURCE_DIR}/cmake/templates/version.h.in"
    "${GE_GENERATED_INCLUDE_DIR}/core/version.h" @ONLY)
set(GE_GENERATED_INCLUDE_DIR "${GE_GENERATED_INCLUDE_DIR}" PARENT_SCOPE)

target_include_directories(engine PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${GE_GENERATED_INCLUDE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

set_target_properties(engine PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON)
target_compile_features(engine PUBLIC cxx_std_20)

gameengine_set_warnings(engine)

if(NOT GAMEENGINE_HEADLESS)
    # No OpenGL link (M8-01): every GL function is loaded through glad from
    # GLFW's proc-address hook, and GLFW opens libGL/libEGL at run time, so
    # libengine references no GL symbol. Linking OpenGL::GL only added NEEDED
    # entries that stopped even the dedicated server starting on a machine
    # without GL libraries (found by the clean-machine package test).
    target_link_libraries(engine PUBLIC ${CMAKE_DL_LIBS})

    # GLFW is an implementation detail of the window layer: core/window.h
    # forward-declares GLFWwindow, and only the platform sources include a GLFW
    # header. It is therefore linked by *library path*, not by CMake target.
    #
    # Linking the target (even PRIVATE) does not work for a static library:
    # CMake records the dependency in the export set and then fails with
    # "requires target glfw that is not in any export set", because neither a
    # system GLFW found through pkg-config nor a CPM-built one is exported. Using
    # the resolved library paths keeps the export set clean and still links.
    # GLFW is linked by its resolved library path, never by target. Two cases:
    #
    #  - A CPM-built GLFW is a real target with object files, so it is folded in
    #    like the other vendor code.
    #  - A system GLFW is an IMPORTED target (from glfw3Config.cmake) or a plain
    #    pkg-config library. An imported target has no object files, so it is
    #    linked through its IMPORTED_LOCATION, which is a path and therefore
    #    carries no target dependency into the export set.
    set(_ge_glfw_target "")
    if(TARGET glfw)
        set(_ge_glfw_target glfw)
    elseif(TARGET glfw::glfw)
        set(_ge_glfw_target glfw::glfw)
    endif()

    if(_ge_glfw_target)
        get_target_property(_ge_glfw_imported ${_ge_glfw_target} IMPORTED)
        if(_ge_glfw_imported)
            # Imported: link the file a linker needs, and its include dirs.
            # TARGET_LINKER_FILE is the library itself on Linux and macOS but
            # the import library of a shared GLFW on Windows, chosen for the
            # build's configuration. LOCATION there is the DLL, which the
            # linker rejects (LNK1107), and with vcpkg's multi-config targets
            # the debug one. The installed package names the glfw target,
            # which its config file finds again.
            target_link_libraries(engine PRIVATE
                "$<BUILD_INTERFACE:$<TARGET_LINKER_FILE:${_ge_glfw_target}>>"
                $<INSTALL_INTERFACE:glfw>)
            get_target_property(_ge_glfw_includes ${_ge_glfw_target} INTERFACE_INCLUDE_DIRECTORIES)
            if(_ge_glfw_includes)
                target_include_directories(engine SYSTEM PRIVATE ${_ge_glfw_includes})
            endif()
        else()
            # A source-built target: fold its objects in.
            target_sources(engine PRIVATE $<TARGET_OBJECTS:${_ge_glfw_target}>)
            target_include_directories(engine SYSTEM PRIVATE
                $<TARGET_PROPERTY:${_ge_glfw_target},INTERFACE_INCLUDE_DIRECTORIES>)
            target_compile_definitions(engine PRIVATE
                $<TARGET_PROPERTY:${_ge_glfw_target},INTERFACE_COMPILE_DEFINITIONS>)
        endif()
    else()
        target_link_libraries(engine PRIVATE glfw3)
        if(GLFW3_INCLUDE_DIRS)
            target_include_directories(engine SYSTEM PRIVATE ${GLFW3_INCLUDE_DIRS})
        endif()
    endif()
endif()

# GLM is header-only and genuinely part of the public interface: core/Transform.h
# includes <glm/glm.hpp>, so a consumer needs the include path. It is therefore
# PUBLIC, but wrapped in a BUILD_INTERFACE so the path does not leak into the
# installed export set. A consumer of the installed package supplies its own GLM
# (find_package(glm) in GameEngineConfig.cmake.in), which is the correct
# arrangement: the engine does not ship a vendored copy of a header-only library
# it does not own.
if(TARGET glm::glm)
    target_link_libraries(engine PUBLIC glm::glm)
elseif(GLM_INCLUDE_DIR)
    target_include_directories(engine SYSTEM PUBLIC
        $<BUILD_INTERFACE:${GLM_INCLUDE_DIR}>)
endif()

# M6 networking sources and private ENet objects in both build variants.
# ENet 1.3.18 computes three offsets through a null struct pointer. That is
# undefined C and Clang UBSan catches it on the first received UDP packet.
# Generate a patched build copy; never modify the pinned dependency cache.
file(READ "${GE_ENET_SOURCE_DIR}/protocol.c" _ge_enet_protocol)
string(REPLACE "(size_t) & ((ENetProtocolHeader *) 0) -> sentTime"
    "offsetof(ENetProtocolHeader, sentTime)" _ge_enet_protocol "${_ge_enet_protocol}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/enet_protocol.c"
    CONTENT "#include <stddef.h>\n${_ge_enet_protocol}")
add_library(ge_enet_objs OBJECT
    "${GE_ENET_SOURCE_DIR}/callbacks.c" "${GE_ENET_SOURCE_DIR}/compress.c"
    "${GE_ENET_SOURCE_DIR}/host.c" "${GE_ENET_SOURCE_DIR}/list.c"
    "${GE_ENET_SOURCE_DIR}/packet.c" "${GE_ENET_SOURCE_DIR}/peer.c"
    "${CMAKE_CURRENT_BINARY_DIR}/enet_protocol.c" "${GE_ENET_SOURCE_DIR}/unix.c"
    "${GE_ENET_SOURCE_DIR}/win32.c")
target_include_directories(ge_enet_objs SYSTEM PRIVATE "${GE_ENET_SOURCE_DIR}/include")
if(NOT WIN32)
    target_compile_definitions(ge_enet_objs PRIVATE HAS_FCNTL=1 HAS_POLL=1
        HAS_GETADDRINFO=1 HAS_GETNAMEINFO=1 HAS_INET_PTON=1 HAS_INET_NTOP=1
        HAS_MSGHDR_FLAGS=1 HAS_SOCKLEN_T=1)
else()
    target_link_libraries(engine PRIVATE winmm ws2_32 dbghelp)
endif()
set_target_properties(ge_enet_objs PROPERTIES POSITION_INDEPENDENT_CODE ON
    C_CLANG_TIDY "" CXX_CLANG_TIDY "")
if(NOT MSVC)
    target_compile_options(ge_enet_objs PRIVATE -w)
endif()
target_sources(engine PRIVATE $<TARGET_OBJECTS:ge_enet_objs>
    src/net/transport.cpp src/net/security.cpp src/net/protocol.cpp
    src/net/simulation.cpp src/net/replication.cpp src/net/fps_replication.cpp
    src/net/lag_compensation.cpp src/net/session.cpp src/net/demo.cpp src/net/client_bot.cpp
    src/gameplay/humanoid.cpp src/gameplay/fps_map.cpp src/gameplay/fps_pawn.cpp
    src/gameplay/fps_bot.cpp src/gameplay/competitive_match.cpp)
target_include_directories(engine SYSTEM PRIVATE "${GE_ENET_SOURCE_DIR}/include")
target_link_libraries(engine PRIVATE OpenSSL::Crypto)
