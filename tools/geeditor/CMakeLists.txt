# tools/geeditor/CMakeLists.txt (M4-05)
#
# geeditor_core: the editor model (document, selection, undo/redo, picking,
#   gizmo math, camera, asset browser, source watcher, play-in-editor, script
#   console). No UI dependency, so it is unit-tested on the CPU.
# geeditor: the Dear ImGui (docking) application on top of it.

add_library(geeditor_core STATIC
    src/commands.cpp
    src/editor_context.cpp
    src/picking.cpp
    src/gizmo.cpp
    src/editor_tools.cpp
    src/editor_script.cpp
)
add_library(GameEngine::geeditor_core ALIAS geeditor_core)
target_include_directories(geeditor_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(geeditor_core PUBLIC GameEngine::gecook_lib)
set_target_properties(geeditor_core PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
gameengine_set_warnings(geeditor_core)

if(NOT GAMEENGINE_HEADLESS)
    add_library(geeditor_ui STATIC app/editor_ui.cpp)
    target_include_directories(geeditor_ui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/app")
    target_include_directories(geeditor_ui SYSTEM PUBLIC "${GE_IMGUI_INCLUDE_DIR}")
    # Must match the definitions ImGui was compiled with inside libengine.
    target_compile_definitions(geeditor_ui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS=1)
    target_link_libraries(geeditor_ui PUBLIC GameEngine::geeditor_core)
    gameengine_set_warnings(geeditor_ui)

    add_executable(geeditor app/main.cpp)
    target_link_libraries(geeditor PRIVATE geeditor_ui)
    gameengine_set_warnings(geeditor)
    install(TARGETS geeditor RUNTIME_DEPENDENCY_SET GameEngineRuntime RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
