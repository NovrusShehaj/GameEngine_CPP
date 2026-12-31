# tools/gecook/CMakeLists.txt (M4-02, M4-07, D-12)
# Builds `gecook_lib` (reusable in-process cooker library for CLI & tests) and
# the standalone `gecook` command-line asset cooker executable.

add_library(gecook_lib STATIC
    src/cooker.cpp
    src/bake_hooks.cpp
    src/cook_animation.cpp
)
add_library(GameEngine::gecook_lib ALIAS gecook_lib)

target_include_directories(gecook_lib PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_include_directories(gecook_lib SYSTEM PRIVATE "${GE_SIMDUTF_DIR}")
if(GE_MIKKTSPACE_SOURCE_DIR)
    target_include_directories(gecook_lib SYSTEM PRIVATE "${GE_MIKKTSPACE_SOURCE_DIR}")
elseif(GE_MIKKTSPACE_INCLUDE_DIR)
    target_include_directories(gecook_lib SYSTEM PRIVATE "${GE_MIKKTSPACE_INCLUDE_DIR}")
endif()

# The cooker is the only shipped code that parses third-party formats (M4-07).
target_link_libraries(gecook_lib PUBLIC GameEngine::engine GameEngine::importers)
gameengine_set_warnings(gecook_lib)

add_executable(gecook src/main.cpp)
target_link_libraries(gecook PRIVATE GameEngine::gecook_lib)
gameengine_set_warnings(gecook)

install(TARGETS gecook RUNTIME_DEPENDENCY_SET GameEngineRuntime RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
