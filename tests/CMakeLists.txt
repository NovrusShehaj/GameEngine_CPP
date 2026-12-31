# Test suite (M1-14, M3-01..M3-10).
#
# CTest labels:
#   cpu  - no GL context, no window, no display required
#   gl   - needs a display and an OpenGL 4.6 Core driver (Xvfb + Mesa llvmpipe in CI)

set(GE_CPU_TEST_SOURCES
    test_main.cpp
    m8_shipping_tests.cpp
    m8_lua_tests.cpp
    m8_review_tests.cpp
    frame_clock_tests.cpp
    ecs_tests.cpp
    ecs_storage_tests.cpp
    m2_ecs_v2_tests.cpp
    m2_memory_tests.cpp
    m2_job_tests.cpp
    scene_tests.cpp
    scene_ecs_tests.cpp
    transform_v2_tests.cpp
    camera_relative_tests.cpp
    log_tests.cpp
    input_tests.cpp
    lifecycle_tests.cpp
    regression_tests.cpp
    m4_review_core_tests.cpp
    m4_scene_serialization_tests.cpp
    m5_physics_tests.cpp
    m5_character_tests.cpp
    m5_input_tests.cpp
    m5_animation_tests.cpp
    m5_audio_tests.cpp
    m5_gameplay_tests.cpp
    m5_save_tests.cpp
    m7_world_partition_tests.cpp
    m7_terrain_tests.cpp
    m7_environment_tests.cpp
    m7_hlod_foliage_tests.cpp
    m7_vehicle_tests.cpp
    m7_navigation_tests.cpp
    m7_population_tests.cpp
    m7_open_world_tests.cpp
    m7_telemetry_tests.cpp
    m5_review_tests.cpp
    m7_review_tests.cpp
)

set(GE_RENDER_CPU_TEST_SOURCES
    ownership_tests.cpp
    render_smoke_tests.cpp
    asset_tests.cpp
    gl_error_tests.cpp
    m3_cpu_renderer_tests.cpp
    m5_effects_tests.cpp
    m5_ui_tests.cpp
    m7_gpu_driven_tests.cpp
    m7_review_render_tests.cpp
)

if(NOT GAMEENGINE_HEADLESS)
    list(APPEND GE_CPU_TEST_SOURCES ${GE_RENDER_CPU_TEST_SOURCES})
endif()
if(TARGET GameEngine::gecook_lib)
    list(APPEND GE_CPU_TEST_SOURCES
        m4_asset_pipeline_tests.cpp
        m4_runtime_asset_system_tests.cpp
    )
    if(NOT GAMEENGINE_HEADLESS)
        list(APPEND GE_CPU_TEST_SOURCES asset_policy_tests.cpp m4_level_authoring_tests.cpp
             m4_review_tests.cpp)
    endif()
endif()

add_executable(engine_tests ${GE_CPU_TEST_SOURCES})
target_link_libraries(engine_tests PRIVATE GameEngine::engine GameEngine::importers)
if(TARGET GameEngine::gecook_lib)
    target_link_libraries(engine_tests PRIVATE GameEngine::gecook_lib)
endif()
if(TARGET GameEngine::geeditor_core)
    target_sources(engine_tests PRIVATE m4_editor_tests.cpp m4_review_editor_tests.cpp)
    target_link_libraries(engine_tests PRIVATE GameEngine::geeditor_core)
endif()

# One game module built twice, for the hot-reload tests in m5_review_tests.cpp.
foreach(_ge_module a b)
    add_library(ge_test_game_module_${_ge_module} MODULE m5_test_game_module.cpp)
    target_link_libraries(ge_test_game_module_${_ge_module} PRIVATE GameEngine::engine)
    target_compile_definitions(ge_test_game_module_${_ge_module} PRIVATE
        "GE_TEST_MODULE_NAME=\"module-${_ge_module}\"")
    gameengine_set_warnings(ge_test_game_module_${_ge_module})
    add_dependencies(engine_tests ge_test_game_module_${_ge_module})
endforeach()
# The tag is the module's letter ('a' = 97, 'b' = 98).
target_compile_definitions(ge_test_game_module_a PRIVATE GE_TEST_MODULE_TAG=97)
target_compile_definitions(ge_test_game_module_b PRIVATE GE_TEST_MODULE_TAG=98)
target_compile_definitions(engine_tests PRIVATE
    "GE_TEST_MODULE_A=\"$<TARGET_FILE:ge_test_game_module_a>\""
    "GE_TEST_MODULE_B=\"$<TARGET_FILE:ge_test_game_module_b>\"")
if(TARGET gecook)
    add_dependencies(engine_tests gecook)
    target_compile_definitions(engine_tests PRIVATE
        GECOOK_EXECUTABLE_PATH="$<TARGET_FILE:gecook>"
    )
endif()
target_include_directories(engine_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
    # m8_review_tests: the Capstone client's saved-bindings helper and the
    # engine's internal connect limiter.
    "${CMAKE_CURRENT_SOURCE_DIR}/../games/capstone_fps"
    "${CMAKE_CURRENT_SOURCE_DIR}/../engine/src")
target_compile_definitions(engine_tests PRIVATE
    GE_SOURCE_ROOT_DIR="${CMAKE_SOURCE_DIR}"
)
gameengine_set_warnings(engine_tests)
# GCC 16's -Wnull-dereference reports false positives on std::span construction
# from a std::vector inside the M4 level-authoring tests (it cannot prove the
# vector is non-empty across an inlined ranges::size call). The warning is a
# Release-only analysis artefact, not a real defect: the same code is clean
# under Clang and under ASan+UBSan. Scoped to this target rather than disabled
# project-wide.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 16)
    target_compile_options(engine_tests PRIVATE -Wno-null-dereference)
endif()

add_test(NAME engine_tests COMMAND engine_tests)
set_tests_properties(engine_tests PROPERTIES LABELS "cpu" TIMEOUT 120)

# Allocation-failure injection replaces the global operator new, so it runs in
# its own binary instead of inside engine_tests.
add_executable(pool_failure_tests test_main.cpp pool_failure_tests.cpp)
target_link_libraries(pool_failure_tests PRIVATE GameEngine::engine)
target_include_directories(pool_failure_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
gameengine_set_warnings(pool_failure_tests)
add_test(NAME pool_failure_tests COMMAND pool_failure_tests)
set_tests_properties(pool_failure_tests PROPERTIES LABELS "cpu" TIMEOUT 60)

if(NOT GAMEENGINE_HEADLESS)
    # Real OpenGL 4.6 Core context & M3-10 golden-image regression suite.
    add_executable(gl_context_tests
        gl_context_main.cpp
        gl_context_support.cpp
        gl_context_tests.cpp
        demo_render_tests.cpp
        m3_golden_renderer_tests.cpp
        m5_review_gl_tests.cpp
        m7_review_gl_tests.cpp
    )
    # m5_review_gl_tests.cpp drives the engine's RmlUi renderer, whose header
    # includes RmlUi. The engine adds RmlUi's include path privately (see
    # engine/CMakeLists.txt), so this target adds it the same way.
    if(TARGET rmlui_core)
        target_include_directories(gl_context_tests SYSTEM PRIVATE "${GE_RMLUI_SOURCE_DIR}/Include")
        target_compile_definitions(gl_context_tests PRIVATE
            $<TARGET_PROPERTY:rmlui_core,INTERFACE_COMPILE_DEFINITIONS>)
    endif()
    target_link_libraries(gl_context_tests PRIVATE GameEngine::engine GameEngine::importers)
    if(TARGET GameEngine::gecook_lib)
        target_link_libraries(gl_context_tests PRIVATE GameEngine::gecook_lib)
    endif()
    # M4-05: the geeditor UI driven by synthetic ImGui input on a real context.
    if(TARGET geeditor_ui)
        target_sources(gl_context_tests PRIVATE m4_editor_gl_tests.cpp)
        target_link_libraries(gl_context_tests PRIVATE geeditor_ui)
    endif()
    # The GL context tests create a real window, so they include GLFW directly.
    # The engine links GLFW privately (it is an implementation detail of the
    # window layer), so the test target resolves it itself.
    if(TARGET glfw)
        target_link_libraries(gl_context_tests PRIVATE glfw)
    elseif(TARGET glfw::glfw)
        target_link_libraries(gl_context_tests PRIVATE glfw::glfw)
    elseif(GLFW3_LIBRARIES)
        target_include_directories(gl_context_tests SYSTEM PRIVATE ${GLFW3_INCLUDE_DIRS})
        target_link_libraries(gl_context_tests PRIVATE ${GLFW3_LIBRARIES})
    endif()
    target_include_directories(gl_context_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(gl_context_tests PRIVATE
        GE_SOURCE_ROOT_DIR="${CMAKE_SOURCE_DIR}"
    )
    gameengine_set_warnings(gl_context_tests)

    add_test(NAME gl_context_tests COMMAND gl_context_tests)
    set_tests_properties(gl_context_tests PROPERTIES
        LABELS "gl"
        TIMEOUT 360
        SKIP_RETURN_CODE 77)

    # Standalone 1080p Sponza + 10k-instance benchmark & KHR_debug soak runner.
    add_executable(m3_sponza_perf_soak
        m3_sponza_perf_soak.cpp
    )
    target_link_libraries(m3_sponza_perf_soak PRIVATE GameEngine::engine GameEngine::importers)
    if(TARGET glfw)
        target_link_libraries(m3_sponza_perf_soak PRIVATE glfw)
    elseif(TARGET glfw::glfw)
        target_link_libraries(m3_sponza_perf_soak PRIVATE glfw::glfw)
    elseif(GLFW3_LIBRARIES)
        target_include_directories(m3_sponza_perf_soak SYSTEM PRIVATE ${GLFW3_INCLUDE_DIRS})
        target_link_libraries(m3_sponza_perf_soak PRIVATE ${GLFW3_LIBRARIES})
    endif()
    gameengine_set_warnings(m3_sponza_perf_soak)

    # Automated binary symbol check enforcing "no GL symbol referenced outside rhi/gl46"
    if(UNIX AND NOT APPLE)
        add_test(NAME gl_symbol_isolation
                 COMMAND ${CMAKE_COMMAND}
                         -DENGINE_BUILD_DIR=${CMAKE_BINARY_DIR}/engine
                         -P ${CMAKE_CURRENT_SOURCE_DIR}/check_gl_isolation.cmake)
        set_tests_properties(gl_symbol_isolation PROPERTIES LABELS "cpu" TIMEOUT 60)
    endif()
endif()

# M4-06: Blender -> glTF -> gecook round trip through the GameEngine add-on.
# Needs Blender: either a Python with the `bpy` module (pip install bpy) or a
# Blender executable. CI installs bpy; locally, point one of these at it.
set(GE_BLENDER_PYTHON "" CACHE FILEPATH "Python interpreter that can import bpy")
set(GE_BLENDER_EXECUTABLE "" CACHE FILEPATH "Blender executable")
if(TARGET gecook AND (GE_BLENDER_PYTHON OR GE_BLENDER_EXECUTABLE))
    set(_ge_blender_script ${CMAKE_CURRENT_SOURCE_DIR}/blender/blender_level_roundtrip.py)
    set(_ge_blender_args --gecook $<TARGET_FILE:gecook> --work ${CMAKE_CURRENT_BINARY_DIR}/blender_roundtrip)
    if(GE_BLENDER_PYTHON)
        add_test(NAME blender_level_roundtrip
                 COMMAND ${GE_BLENDER_PYTHON} ${_ge_blender_script} ${_ge_blender_args})
    else()
        add_test(NAME blender_level_roundtrip
                 COMMAND ${GE_BLENDER_EXECUTABLE} -b --factory-startup -P ${_ge_blender_script}
                         -- ${_ge_blender_args})
    endif()
    set_tests_properties(blender_level_roundtrip PROPERTIES LABELS "blender" TIMEOUT 300)
endif()

# M4-05: the real geeditor binary builds, saves and re-saves a level from a script.
# The windowed run renders every frame (needs a display, like the gl label);
# --headless runs the same script without a window.
#
# Programs that open a window print this when there is no display or no
# OpenGL 4.6 core context. Their tests then report as skipped, as
# gl_context_tests does with exit code 77, rather than as failures.
set(GE_NO_WINDOW_SKIP_REGEX "glfwCreateWindow failed")
if(TARGET geeditor)
    set(_ge_editor_fixture ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/editor_project)
    foreach(_ge_mode windowed headless)
        set(_ge_headless OFF)
        set(_ge_label gl)
        if(_ge_mode STREQUAL "headless")
            set(_ge_headless ON)
            set(_ge_label cpu)
        endif()
        add_test(NAME geeditor_script_${_ge_mode}
                 COMMAND ${CMAKE_COMMAND}
                         -DGEEDITOR=$<TARGET_FILE:geeditor>
                         -DFIXTURE=${_ge_editor_fixture}
                         -DWORK=${CMAKE_CURRENT_BINARY_DIR}/geeditor_script_${_ge_mode}
                         -DSCRIPT=${_ge_editor_fixture}/build_arena.gescript
                         -DHEADLESS=${_ge_headless}
                         -P ${CMAKE_CURRENT_SOURCE_DIR}/run_geeditor_script.cmake)
        set_tests_properties(geeditor_script_${_ge_mode} PROPERTIES LABELS "${_ge_label}" TIMEOUT 300)
        if(NOT _ge_headless)
            set_tests_properties(geeditor_script_${_ge_mode} PROPERTIES
                SKIP_REGULAR_EXPRESSION "${GE_NO_WINDOW_SKIP_REGEX}")
        endif()
    endforeach()
endif()

# M4-07 / D-12: no third-party source-format parser in the runtime library.
if(UNIX AND NOT APPLE)
    add_test(NAME runtime_parser_isolation
             COMMAND ${CMAKE_COMMAND}
                     -DENGINE_LIBRARY=$<TARGET_FILE:engine>
                     -DENGINE_SOURCE_DIR=${CMAKE_SOURCE_DIR}/engine
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/check_runtime_parsers.cmake)
    set_tests_properties(runtime_parser_isolation PROPERTIES LABELS "cpu" TIMEOUT 120)
endif()

# The real Application loop with a window, driven by a counting clock. Headless
# builds have no Application.
if(NOT GAMEENGINE_HEADLESS)
    add_executable(application_loop_tests application_loop_tests.cpp)
    target_link_libraries(application_loop_tests PRIVATE GameEngine::engine)
    target_include_directories(application_loop_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    gameengine_set_warnings(application_loop_tests)
    add_test(NAME application_loop_tests COMMAND application_loop_tests)
    set_tests_properties(application_loop_tests PROPERTIES
        LABELS "gl"
        TIMEOUT 60
        SKIP_RETURN_CODE 77)
endif()

# Out-of-tree add_subdirectory consumption (M1-16).
add_test(NAME consumer_subdirectory
         COMMAND ${CMAKE_COMMAND}
                 -S ${CMAKE_CURRENT_SOURCE_DIR}/consumer
                 -B ${CMAKE_CURRENT_BINARY_DIR}/consumer-build
                 -G "${CMAKE_GENERATOR}"
                 -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
                 -DCMAKE_PREFIX_PATH=${CMAKE_PREFIX_PATH}
                 -DCPM_SOURCE_CACHE=${CPM_SOURCE_CACHE}
                 -DGAMEENGINE_HEADLESS=${GAMEENGINE_HEADLESS})
set_tests_properties(consumer_subdirectory PROPERTIES LABELS "cpu" TIMEOUT 240)

# M7-11: the headless capture harness is a CI gate, not a manual tool.
if(TARGET m7_capture)
    # Under sanitizers the RSS-based gates (memory slope, peak RAM) measure the
    # sanitizer's allocator and shadow memory, not the engine: the run must
    # still finish without a sanitizer report, but --strict is for normal builds.
    if(GAMEENGINE_ENABLE_SANITIZERS)
        set(_ge_capture_strict "")
    else()
        set(_ge_capture_strict --strict)
    endif()
    add_test(NAME m7_capture_smoke
             COMMAND m7_capture --mode both --seconds 0.5 --warmup 0.5
                     --output ${CMAKE_CURRENT_BINARY_DIR}/m7_capture_smoke ${_ge_capture_strict})
    set_tests_properties(m7_capture_smoke PROPERTIES LABELS "cpu" TIMEOUT 300)
    # A mistyped duration used to become 0 s: nothing recorded, and exit 0
    # without --strict. It must be refused before anything runs.
    add_test(NAME m7_capture_rejects_bad_duration
             COMMAND m7_capture --seconds ten --output ${CMAKE_CURRENT_BINARY_DIR}/m7_capture_bad)
    set_tests_properties(m7_capture_rejects_bad_duration PROPERTIES LABELS "cpu" TIMEOUT 60
                         PASS_REGULAR_EXPRESSION "--seconds needs a positive number")
endif()

# M6: Capstone A networking and match tests. They load the real cooked map,
# so they need the content gecook produces (GAMEENGINE_BUILD_TOOLS).
if(TARGET capstone_content)
    add_executable(m6_network_tests m6_main.cpp m6_network_tests.cpp)
    target_link_libraries(m6_network_tests PRIVATE GameEngine::engine OpenSSL::Crypto)
    target_compile_definitions(m6_network_tests PRIVATE GE_CAPSTONE_PAK="${GE_CAPSTONE_PAK}")
    add_dependencies(m6_network_tests capstone_content)
    gameengine_set_warnings(m6_network_tests)
    add_test(NAME m6_network_tests COMMAND m6_network_tests)
    set_tests_properties(m6_network_tests PROPERTIES LABELS "cpu;network" TIMEOUT 1200)
else()
    message(WARNING "m6_network_tests needs gecook (GAMEENGINE_BUILD_TOOLS=ON) to cook the capstone map")
endif()

# M6-08: the graphical client on a real GL context: play against a bot server,
# then replay the recording in the demo viewer; both frames must show the map.
if(TARGET gefps AND TARGET capstone_content)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME capstone_client_smoke
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/run_capstone_client.py
                     --bin $<TARGET_FILE_DIR:gefps>)
    set_tests_properties(capstone_client_smoke PROPERTIES LABELS "gl;network" TIMEOUT 300
        SKIP_REGULAR_EXPRESSION "${GE_NO_WINDOW_SKIP_REGEX}")
endif()

# M8-02: the in-process crash pipeline, end to end on the real (stripped)
# geserver: report -> intake -> symbols by build ID from the symbol server.
# The crash handler stands down under sanitizers, so the test does too.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET geserver AND NOT GAMEENGINE_ENABLE_SANITIZERS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME m8_crash_reporting COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/m8_crash_pipeline_test.py --binary $<TARGET_FILE:geserver>)
    set_tests_properties(m8_crash_reporting PROPERTIES LABELS "shipping" TIMEOUT 300)
endif()

# M8-01: the SDK API surface may only grow within a minor version. The
# baseline is recorded from a windowed GCC build without LTO (LTO objects
# carry IR, not symbols); scripts/api_surface.py documents the procedure.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND NOT GAMEENGINE_HEADLESS AND NOT GAMEENGINE_ENABLE_LTO)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME m8_api_surface COMMAND ${Python3_EXECUTABLE}
        ${PROJECT_SOURCE_DIR}/scripts/api_surface.py check --library $<TARGET_FILE:engine>
        --baseline ${PROJECT_SOURCE_DIR}/docs/api/surface-${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.txt)
    set_tests_properties(m8_api_surface PROPERTIES LABELS "cpu;shipping" TIMEOUT 120)
endif()

# M8-05: the "make your first game" tutorial builds and plays to the end.
if(NOT GAMEENGINE_HEADLESS)
    add_subdirectory("${PROJECT_SOURCE_DIR}/examples/first_game"
                     "${CMAKE_BINARY_DIR}/examples/first_game")
    gameengine_set_warnings(first_game)
    add_test(NAME m8_first_game_tutorial COMMAND first_game --autoplay --frames 3000)
    set_tests_properties(m8_first_game_tutorial PROPERTIES LABELS "gl" TIMEOUT 120
        SKIP_REGULAR_EXPRESSION "${GE_NO_WINDOW_SKIP_REGEX}")
endif()

# M8-04: every string the Capstone A client translates has a Spanish entry.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
# Dependency-free validation of the archive contract (not Windows execution).
add_test(NAME m8_windows_archive_validator COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/m8_windows_archive_test.py)
set_tests_properties(m8_windows_archive_validator PROPERTIES LABELS "cpu;shipping" TIMEOUT 60)

add_test(NAME m8_localization_coverage COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/m8_localization_coverage_test.py)
set_tests_properties(m8_localization_coverage PROPERTIES LABELS "cpu" TIMEOUT 60)

# M8-07: sandboxed Lua mods in a real bots-only geserver match.
if(TARGET geserver AND TARGET capstone_content)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME m8_server_mods COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/m8_server_mods_test.py --server $<TARGET_FILE:geserver>)
    set_tests_properties(m8_server_mods PROPERTIES LABELS "network;shipping" TIMEOUT 400)
endif()

# M8 diagnostics use real ELF executables, split symbols and an OS core dump.
# Explicit opt-in because container ptrace policies can prohibit capture.
option(GAMEENGINE_TEST_CRASH_PIPELINE "Exercise native debugger/core symbolication" OFF)
if(GAMEENGINE_TEST_CRASH_PIPELINE)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "Crash pipeline integration test currently supports Linux")
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME m8_crash_pipeline COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/m8_tools_tests.py)
    set_tests_properties(m8_crash_pipeline PROPERTIES LABELS "shipping" TIMEOUT 240)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME m8_optimization_pipeline COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/m8_optimization_test.py
        --compiler ${CMAKE_CXX_COMPILER} --c-compiler ${CMAKE_C_COMPILER}
        --kind ${CMAKE_CXX_COMPILER_ID})
    set_tests_properties(m8_optimization_pipeline PROPERTIES LABELS "shipping" TIMEOUT 240)
endif()
