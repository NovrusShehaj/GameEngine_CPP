# Fuzz targets for the asset parsers (M1-19).
#
# Built only when GAMEENGINE_BUILD_FUZZERS=ON with a sanitizer-capable toolchain
# (Clang's libFuzzer). Each fuzzer feeds attacker-controlled bytes straight into
# the decoder that the runtime uses, so the corpus exercises the real code path
# rather than a test double.

if(NOT GAMEENGINE_BUILD_FUZZERS)
    return()
endif()

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR
        "GAMEENGINE_BUILD_FUZZERS requires Clang (libFuzzer). "
        "Configure with -DCMAKE_CXX_COMPILER=clang++.")
endif()

add_library(ge_fuzz_targets INTERFACE)
target_compile_options(ge_fuzz_targets INTERFACE
    -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer -g -O1)
target_link_options(ge_fuzz_targets INTERFACE -fsanitize=fuzzer,address,undefined)
target_link_libraries(ge_fuzz_targets INTERFACE GameEngine::engine)

set(FUZZ_CORPORA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/corpora")
file(MAKE_DIRECTORY "${FUZZ_CORPORA_DIR}")

add_executable(fuzz_tga fuzz_tga.cpp)
target_link_libraries(fuzz_tga PRIVATE ge_fuzz_targets)
gameengine_set_warnings(fuzz_tga)
target_compile_options(fuzz_tga PRIVATE -fsanitize=fuzzer-no-link)

add_executable(fuzz_shader_source fuzz_shader_source.cpp)
target_link_libraries(fuzz_shader_source PRIVATE ge_fuzz_targets)
gameengine_set_warnings(fuzz_shader_source)
target_compile_options(fuzz_shader_source PRIVATE -fsanitize=fuzzer-no-link)


add_executable(fuzz_cooked_assets fuzz_cooked_assets.cpp)
target_link_libraries(fuzz_cooked_assets PRIVATE ge_fuzz_targets)
gameengine_set_warnings(fuzz_cooked_assets)
target_compile_options(fuzz_cooked_assets PRIVATE -fsanitize=fuzzer-no-link)

add_executable(fuzz_pak_archive fuzz_pak_archive.cpp)
target_link_libraries(fuzz_pak_archive PRIVATE ge_fuzz_targets)
gameengine_set_warnings(fuzz_pak_archive)
target_compile_options(fuzz_pak_archive PRIVATE -fsanitize=fuzzer-no-link)
# Seed corpora: a valid TGA and a small shader are the interesting starting
# points; the fuzzer mutates outward from there.
if(NOT EXISTS "${FUZZ_CORPORA_DIR}/tga/valid_2x2.tga")
    file(MAKE_DIRECTORY "${FUZZ_CORPORA_DIR}/tga")
endif()

foreach(fuzzer fuzz_tga fuzz_shader_source fuzz_cooked_assets fuzz_pak_archive)
    add_test(NAME ${fuzzer}_smoke
             COMMAND ${fuzzer} -max_total_time=5 -rss_limit_mb=2048)
    set_tests_properties(${fuzzer}_smoke PROPERTIES
        LABELS "fuzz"
        TIMEOUT 120)
endforeach()

# Seed corpora are checked in so a fresh run starts from valid inputs; without
# them the fuzzer rediscovers the header layout from scratch on every run.
set(FUZZ_TGA_CORPUS "${CMAKE_CURRENT_SOURCE_DIR}/corpora/tga")
set(FUZZ_SHADER_CORPUS "${CMAKE_CURRENT_SOURCE_DIR}/corpora/shader")
if(NOT EXISTS "${FUZZ_TGA_CORPUS}")
    message(WARNING "fuzz corpus missing: ${FUZZ_TGA_CORPUS}")
endif()
