cmake_minimum_required(VERSION 3.16)
project(GameEngine VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(GAMEENGINE_BUILD_DEMO "Build the demo game" ON)
option(GAMEENGINE_BUILD_TESTS "Build the test suite (requires the engine demo to be buildable)" OFF)
option(GAMEENGINE_ENABLE_EDITOR "Build the editor (NOT IMPLEMENTED)" OFF)
option(GAMEENGINE_WARNINGS_AS_ERRORS "Treat project warnings as errors" OFF)

# The editor has no entry point or implementation yet. Refuse explicitly rather
# than configure a broken target (PR-01).
if(GAMEENGINE_ENABLE_EDITOR)
    message(FATAL_ERROR
        " GAMEENGINE_ENABLE_EDITOR is ON but the editor is not implemented.\n"
        " There is no editor entry point (editor/main.cpp) or editor target in this\n"
        " repository yet. Turn GAMEENGINE_ENABLE_EDITOR off, or contribute the editor\n"
        " first. This diagnostic is deterministic by design (PR-01).")
endif()

# ---------------------------------------------------------------------------
# Warnings (PR-26)
# ---------------------------------------------------------------------------
include(cmake/ProjectOptions.cmake)
gameengine_apply_project_warnings()

# ---------------------------------------------------------------------------
# Subdirectories
# ---------------------------------------------------------------------------
add_subdirectory(engine)
if(GAMEENGINE_BUILD_DEMO)
    add_subdirectory(games)
endif()
if(GAMEENGINE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# Install rules (PR-14)
# ---------------------------------------------------------------------------
include(GNUInstallDirs)
install(TARGETS engine
        EXPORT GameEngineTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY engine/include/
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
        FILES_MATCHING PATTERN "*.h")
install(EXPORT GameEngineTargets
        NAMESPACE GameEngine::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/GameEngine)
