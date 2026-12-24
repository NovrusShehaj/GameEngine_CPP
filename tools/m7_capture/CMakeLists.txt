# M7-11: headless streaming/fly-through and drive-through capture runner.
add_executable(m7_capture main.cpp)
target_link_libraries(m7_capture PRIVATE GameEngine::engine)
gameengine_set_warnings(m7_capture)
install(TARGETS m7_capture RUNTIME_DEPENDENCY_SET GameEngineRuntime
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
