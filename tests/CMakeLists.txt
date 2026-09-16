# Test suite (PR-16). Builds against the engine target exactly as a consumer
# would (no hand-added include paths).
add_executable(engine_tests
    test_main.cpp
    frame_clock_tests.cpp
    ecs_tests.cpp
    ownership_tests.cpp
    render_smoke_tests.cpp
    scene_tests.cpp
    asset_tests.cpp
    log_tests.cpp
)
target_link_libraries(engine_tests PRIVATE GameEngine::engine)
target_include_directories(engine_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME engine_tests COMMAND engine_tests)
