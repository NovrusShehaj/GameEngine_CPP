# Test suite. Builds against the engine exactly as a consumer would.
#
# CTest labels (M1-14):
#   cpu  - no GL context, no window, no display required
#   gl   - needs a display and a real OpenGL driver (Xvfb + Mesa llvmpipe in CI)
#
# Headless builds (D-10) have no graphics sources at all, so GPU-backed and
# GL-loader suites are omitted rather than stubbed. What remains must still
# pass, which is what proves the core is renderer-independent.

set(GE_CPU_TEST_SOURCES
    test_main.cpp
    frame_clock_tests.cpp
    ecs_tests.cpp
    ecs_storage_tests.cpp
    scene_tests.cpp
    scene_ecs_tests.cpp
    transform_v2_tests.cpp
    camera_relative_tests.cpp
    log_tests.cpp
    input_tests.cpp
    lifecycle_tests.cpp
    regression_tests.cpp
    demo_scene_tests.cpp
)

set(GE_GL_BACKED_TEST_SOURCES
    ownership_tests.cpp
    render_smoke_tests.cpp
    asset_tests.cpp
    asset_policy_tests.cpp
    gl_error_tests.cpp
)

if(NOT GAMEENGINE_HEADLESS)
    list(APPEND GE_CPU_TEST_SOURCES ${GE_GL_BACKED_TEST_SOURCES})
endif()

add_executable(engine_tests ${GE_CPU_TEST_SOURCES})
target_link_libraries(engine_tests PRIVATE GameEngine::engine)
# games/demo is on the path so the demo's scene code is tested, not copied.
target_include_directories(engine_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
                                                ${CMAKE_CURRENT_SOURCE_DIR}/../games/demo)
gameengine_set_warnings(engine_tests)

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
    # Real-context suite: opens a window and issues real GL calls.
    add_executable(gl_context_tests
        gl_context_main.cpp
        gl_context_support.cpp
        gl_context_tests.cpp
        demo_render_tests.cpp
    )
    target_link_libraries(gl_context_tests PRIVATE GameEngine::engine)
    target_include_directories(gl_context_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
                                                        ${CMAKE_CURRENT_SOURCE_DIR}/../games/demo)
    gameengine_set_warnings(gl_context_tests)

    add_test(NAME gl_context_tests COMMAND gl_context_tests)
    # A runner with no display returns 77, which CTest records as SKIPPED
    # rather than a silent pass.
    set_tests_properties(gl_context_tests PROPERTIES
        LABELS "gl"
        TIMEOUT 180
        SKIP_RETURN_CODE 77)

    # The real Application loop with a window, driven by a counting clock.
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
                 -DGAMEENGINE_HEADLESS=${GAMEENGINE_HEADLESS})
set_tests_properties(consumer_subdirectory PROPERTIES LABELS "cpu" TIMEOUT 180)
