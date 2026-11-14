# Capstone A: the 5v5 competitive FPS slice (M6).
#
# Content is cooked at build time by gecook (D-12): the server, the bot
# clients, the demo player and the graphical client all load
# capstone.gepak, never the source .level files. Without gecook
# (GAMEENGINE_BUILD_TOOLS=OFF) the programs still build and take --content.

set(GE_CAPSTONE_CONTENT "${CMAKE_CURRENT_SOURCE_DIR}/content")
set(GE_CAPSTONE_PAK "${CMAKE_CURRENT_BINARY_DIR}/capstone.gepak")
file(GLOB_RECURSE _ge_capstone_sources CONFIGURE_DEPENDS
    "${GE_CAPSTONE_CONTENT}/*.level" "${GE_CAPSTONE_CONTENT}/*.mat"
    "${GE_CAPSTONE_CONTENT}/*.obj" "${GE_CAPSTONE_CONTENT}/*.meta")
if(TARGET gecook)
    add_custom_command(OUTPUT "${GE_CAPSTONE_PAK}"
        COMMAND gecook --source "${GE_CAPSTONE_CONTENT}"
                       --output "${CMAKE_CURRENT_BINARY_DIR}/cook"
                       --pak "${GE_CAPSTONE_PAK}" --no-write-meta
        DEPENDS gecook ${_ge_capstone_sources}
        COMMENT "Cooking Capstone A content"
        VERBATIM)
    add_custom_target(capstone_content ALL DEPENDS "${GE_CAPSTONE_PAK}")
    set(GE_CAPSTONE_PAK "${GE_CAPSTONE_PAK}" PARENT_SCOPE)
endif()

add_library(ge_capstone_common INTERFACE)
target_include_directories(ge_capstone_common INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ge_capstone_common INTERFACE GameEngine::engine)

set(_ge_capstone_programs geserver geclients gedemo)
add_executable(geserver server_main.cpp server_mods.cpp)
add_executable(geclients bot_main.cpp)
add_executable(gedemo demo_main.cpp)

# The graphical client needs a window and a GPU (D-10).
if(NOT GAMEENGINE_HEADLESS)
    add_executable(gefps
        client/main.cpp
        client/fps_client.cpp
        client/fps_view.cpp
        client/fps_hud.cpp)
    target_include_directories(gefps PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/client")
    target_include_directories(gefps SYSTEM PRIVATE "${GE_IMGUI_INCLUDE_DIR}")
    list(APPEND _ge_capstone_programs gefps)
endif()

foreach(_program IN LISTS _ge_capstone_programs)
    target_link_libraries(${_program} PRIVATE ge_capstone_common)
    gameengine_set_warnings(${_program})
    if(TARGET capstone_content)
        add_dependencies(${_program} capstone_content)
    endif()
endforeach()

install(DIRECTORY mods/ DESTINATION ${CMAKE_INSTALL_DATADIR}/GameEngine/mods)
install(TARGETS ${_ge_capstone_programs} RUNTIME_DEPENDENCY_SET GameEngineRuntime
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(TARGET capstone_content)
    install(FILES "${GE_CAPSTONE_PAK}" DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
