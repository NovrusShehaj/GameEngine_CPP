add_executable(demo main.cpp)
target_link_libraries(demo PRIVATE GameEngine::engine)
gameengine_set_warnings(demo)

# Assets are resolved relative to the executable (see core/asset_path.h), not
# the process working directory, so the demo's asset tree is staged next to the
# binary as part of the build. A shipped game replaces this with its installed
# asset directory and GAMEENGINE_ASSET_ROOT.
set(GAMEENGINE_DEMO_ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/../../assets")

add_custom_command(TARGET demo POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${GAMEENGINE_DEMO_ASSETS}"
            "$<TARGET_FILE_DIR:demo>/assets"
    COMMENT "Staging demo assets next to the demo executable")

# The demo needs a display. Running it from CTest would fail on a headless
# runner, so it is registered but excluded from the default test run.
add_test(NAME demo_smoke COMMAND demo)
set_tests_properties(demo_smoke PROPERTIES
    LABELS "demo"
    TIMEOUT 60
    DISABLED TRUE)
