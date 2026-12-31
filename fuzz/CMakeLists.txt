# fuzz/CMakeLists.txt (M1-19, M4-07)
#
# libFuzzer targets for every loader that reads data the shipped runtime
# receives (M4-07: "fuzzing of every cooked-format loader"), plus the
# importer-side TGA decoder and the runtime engine-shader preprocessor.
#
# Built only with GAMEENGINE_BUILD_FUZZERS=ON and Clang. CTest runs each for a
# short smoke budget; scripts/run_fuzz_campaign.py runs the 10 CPU-minute M4
# exit-gate campaign and records the results.

if(NOT GAMEENGINE_BUILD_FUZZERS)
    return()
endif()

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR
        "GAMEENGINE_BUILD_FUZZERS requires Clang (libFuzzer). "
        "Configure with -DCMAKE_CXX_COMPILER=clang++.")
endif()

# Every target in a fuzz build is compiled with -fsanitize=fuzzer-no-link,address,
# undefined (cmake/ProjectOptions.cmake), so engine and vendor code report
# coverage. The fuzzer executables additionally link libFuzzer's main.
add_library(ge_fuzz_targets INTERFACE)
target_compile_options(ge_fuzz_targets INTERFACE -g -O1)
target_link_options(ge_fuzz_targets INTERFACE -fsanitize=fuzzer,address,undefined)
target_link_libraries(ge_fuzz_targets INTERFACE GameEngine::engine)

set(FUZZ_CORPORA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/corpora")

# name -> GE_FUZZ_TARGET id in fuzz_cooked_formats.cpp
set(GE_COOKED_FUZZERS
    fuzz_cooked_mesh=1
    fuzz_cooked_texture=2
    fuzz_cooked_material=3
    fuzz_cooked_shader=4
    fuzz_cooked_audio=5
    fuzz_cooked_scene=6
    fuzz_cooked_prefab=7
    fuzz_cooked_level=8
    fuzz_cook_manifest=9
    fuzz_component_stream=10
    fuzz_cooked_skeleton=11
    fuzz_cooked_clip=12)

set(GE_ALL_FUZZERS fuzz_pak_archive fuzz_tga fuzz_shader_source)
foreach(entry IN LISTS GE_COOKED_FUZZERS)
    string(REPLACE "=" ";" parts "${entry}")
    list(GET parts 0 name)
    list(GET parts 1 id)
    add_executable(${name} fuzz_cooked_formats.cpp)
    target_compile_definitions(${name} PRIVATE GE_FUZZ_TARGET=${id})
    target_link_libraries(${name} PRIVATE ge_fuzz_targets)
    gameengine_set_warnings(${name})
    list(APPEND GE_ALL_FUZZERS ${name})
endforeach()

add_executable(fuzz_pak_archive fuzz_pak_archive.cpp)
target_link_libraries(fuzz_pak_archive PRIVATE ge_fuzz_targets)
gameengine_set_warnings(fuzz_pak_archive)

add_executable(fuzz_tga fuzz_tga.cpp)
target_link_libraries(fuzz_tga PRIVATE ge_fuzz_targets GameEngine::importers)
gameengine_set_warnings(fuzz_tga)

add_executable(fuzz_shader_source fuzz_shader_source.cpp)
target_link_libraries(fuzz_shader_source PRIVATE ge_fuzz_targets)
gameengine_set_warnings(fuzz_shader_source)

# Writes valid seed inputs for every cooked-format fuzzer (checked in under
# fuzz/corpora; regenerate with `fuzz_seed_generator <corpora dir>`).
add_executable(fuzz_seed_generator fuzz_seed_generator.cpp)
target_link_libraries(fuzz_seed_generator PRIVATE GameEngine::engine)
gameengine_set_warnings(fuzz_seed_generator)

foreach(fuzzer IN LISTS GE_ALL_FUZZERS)
    set(corpus "${FUZZ_CORPORA_DIR}/${fuzzer}")
    if(NOT EXISTS "${corpus}")
        message(WARNING "fuzz corpus missing: ${corpus}")
    endif()
    # Smoke run: read-only seeds (-runs over the corpus) plus 20 s of mutation
    # into a scratch directory, so CTest never rewrites the checked-in corpus.
    add_test(NAME ${fuzzer}_smoke
             COMMAND ${fuzzer} -max_total_time=20 -rss_limit_mb=2048 -timeout=10
                     ${CMAKE_CURRENT_BINARY_DIR}/scratch_${fuzzer} ${corpus})
    set_tests_properties(${fuzzer}_smoke PROPERTIES
        LABELS "fuzz"
        TIMEOUT 180
        FIXTURES_REQUIRED fuzz_scratch)
endforeach()
add_test(NAME fuzz_scratch_dirs
         COMMAND ${CMAKE_COMMAND} -E make_directory
                 ${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_cooked_mesh
                 ${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_cooked_texture
                 ${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_cooked_material
                 ${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_cooked_shader
                 ${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_cooked_audio
                 ${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_cooked_scene
                 ${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_cooked_prefab
                 ${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_cooked_level
                 ${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_cook_manifest
                 ${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_component_stream
                 ${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_cooked_skeleton
                 ${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_cooked_clip
                 ${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_pak_archive
                 ${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_tga
                 ${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_shader_source)
set_tests_properties(fuzz_scratch_dirs PROPERTIES FIXTURES_SETUP fuzz_scratch LABELS "fuzz")

# M6-06: raw and authenticated application protocol + server state machine.
add_executable(fuzz_network_protocol fuzz_network_protocol.cpp fuzz_enet_driver.c)
target_include_directories(fuzz_network_protocol SYSTEM PRIVATE "${GE_ENET_SOURCE_DIR}/include")
target_include_directories(fuzz_network_protocol PRIVATE "${CMAKE_BINARY_DIR}/engine")
# This translation unit contains upstream C, with the same private platform defines.
if(NOT WIN32)
    set_source_files_properties(fuzz_enet_driver.c PROPERTIES COMPILE_OPTIONS "-w")
endif()
target_link_libraries(fuzz_network_protocol PRIVATE ge_fuzz_targets)
gameengine_set_warnings(fuzz_network_protocol)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_network_protocol")
add_test(NAME fuzz_network_protocol_smoke COMMAND fuzz_network_protocol
    -max_total_time=20 -rss_limit_mb=2048 -timeout=10
    "${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_network_protocol"
    "${FUZZ_CORPORA_DIR}/fuzz_network_protocol")
set_tests_properties(fuzz_network_protocol_smoke PROPERTIES LABELS "fuzz;network" TIMEOUT 120)

# M8-06: native Detour tile boundary and M5/M7 save readers.
add_executable(fuzz_shipping_loaders fuzz_shipping_loaders.cpp)
target_link_libraries(fuzz_shipping_loaders PRIVATE ge_fuzz_targets)
gameengine_set_warnings(fuzz_shipping_loaders)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_shipping_loaders")
add_test(NAME fuzz_shipping_loaders_smoke COMMAND fuzz_shipping_loaders
    -max_total_time=20 -rss_limit_mb=2048 -timeout=10
    "${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_shipping_loaders"
    "${FUZZ_CORPORA_DIR}/fuzz_shipping_loaders")
set_tests_properties(fuzz_shipping_loaders_smoke PROPERTIES LABELS "fuzz" TIMEOUT 120)

# M8-07: arbitrary text as a sandboxed Lua mod.
add_executable(fuzz_lua_sandbox fuzz_lua_sandbox.cpp)
target_link_libraries(fuzz_lua_sandbox PRIVATE ge_fuzz_targets)
gameengine_set_warnings(fuzz_lua_sandbox)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_lua_sandbox")
add_test(NAME fuzz_lua_sandbox_smoke COMMAND fuzz_lua_sandbox
    -max_total_time=20 -rss_limit_mb=2048 -timeout=10
    "${CMAKE_CURRENT_BINARY_DIR}/scratch_fuzz_lua_sandbox"
    "${FUZZ_CORPORA_DIR}/fuzz_lua_sandbox")
set_tests_properties(fuzz_lua_sandbox_smoke PROPERTIES LABELS "fuzz" TIMEOUT 120)
