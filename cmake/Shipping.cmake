# M8-01: opt-in shipping flags, private to project targets.
include_guard(GLOBAL)
option(GAMEENGINE_ENABLE_LTO "Enable checked interprocedural optimization" OFF)
set(GAMEENGINE_PGO "OFF" CACHE STRING "OFF, GENERATE, or USE (GCC/Clang)")
set_property(CACHE GAMEENGINE_PGO PROPERTY STRINGS OFF GENERATE USE)
set(GAMEENGINE_PROFILE_PATH "" CACHE PATH "GCC profile directory or Clang merged .profdata file")
# M8-01: link libstdc++/libgcc statically into executables (Linux, GCC/Clang),
# so a package runs on distributions whose C++ runtime is older than the build
# host's. glibc stays dynamic: build releases on the oldest supported distro.
option(GAMEENGINE_STATIC_CXX_RUNTIME "Statically link the C++ runtime into executables" OFF)
if(NOT GAMEENGINE_PGO MATCHES "^(OFF|GENERATE|USE)$")
    message(FATAL_ERROR "GAMEENGINE_PGO must be OFF, GENERATE or USE")
endif()
if(GAMEENGINE_ENABLE_LTO OR NOT GAMEENGINE_PGO STREQUAL "OFF")
    if(GAMEENGINE_ENABLE_SANITIZERS OR GAMEENGINE_BUILD_FUZZERS)
        message(FATAL_ERROR "Use a separate build for shipping optimization and sanitizers")
    endif()
    if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo)$")
        message(FATAL_ERROR "Shipping optimization requires Release or RelWithDebInfo")
    endif()
endif()
if(GAMEENGINE_ENABLE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _ge_ipo OUTPUT _ge_ipo_error LANGUAGES C CXX)
    if(NOT _ge_ipo)
        message(FATAL_ERROR "LTO unavailable: ${_ge_ipo_error}")
    endif()
endif()
if(NOT GAMEENGINE_PGO STREQUAL "OFF")
    if(MSVC OR NOT CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
        message(FATAL_ERROR "PGO currently supports GCC and Clang on Linux only")
    endif()
    if(NOT IS_ABSOLUTE "${GAMEENGINE_PROFILE_PATH}")
        message(FATAL_ERROR "Set an absolute GAMEENGINE_PROFILE_PATH")
    endif()
    if(GAMEENGINE_PGO STREQUAL "USE" AND NOT EXISTS "${GAMEENGINE_PROFILE_PATH}")
        message(FATAL_ERROR "PGO profile is missing; train the GENERATE build first")
    endif()
    if(GAMEENGINE_PGO STREQUAL "USE" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        file(GLOB_RECURSE _ge_profiles "${GAMEENGINE_PROFILE_PATH}/*.gcda")
        if(NOT _ge_profiles)
            message(FATAL_ERROR "GCC profile directory contains no .gcda files")
        endif()
    endif()
endif()

function(gameengine_shipping_target target)
    if(GAMEENGINE_ENABLE_LTO)
        set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
        set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE)
    endif()
    if(MSVC)
        target_compile_options(${target} PRIVATE $<$<CONFIG:Release>:/Zi>)
        target_link_options(${target} PRIVATE $<$<CONFIG:Release>:/DEBUG:FULL>)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_compile_options(${target} PRIVATE $<$<CONFIG:Release>:-g>)
        target_link_options(${target} PRIVATE -Wl,--build-id=sha1)
    endif()
    get_target_property(_ge_type ${target} TYPE)
    # Bundled libraries' own dependencies (FreeType needs libpng) must resolve
    # from the package too. DT_RUNPATH covers only an executable's direct
    # dependencies; DT_RPATH covers the whole load and wins over system copies.
    if(GAMEENGINE_BUNDLE_RUNTIME_DEPS AND _ge_type STREQUAL "EXECUTABLE"
       AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_options(${target} PRIVATE -Wl,--disable-new-dtags)
    endif()
    if(GAMEENGINE_STATIC_CXX_RUNTIME AND _ge_type STREQUAL "EXECUTABLE"
       AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
        target_link_options(${target} PRIVATE -static-libstdc++ -static-libgcc)
    endif()
    if(NOT GAMEENGINE_PGO STREQUAL "OFF")
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(${target} PRIVATE "-fprofile-prefix-path=${CMAKE_BINARY_DIR}")
            if(GAMEENGINE_PGO STREQUAL "GENERATE")
                set(_flags "-fprofile-generate=${GAMEENGINE_PROFILE_PATH}" -fprofile-update=atomic)
            else()
                # Code the training never ran has no profile; that is normal,
                # so -Wno-missing-profile. A stale profile stays an error.
                # -fprofile-partial-training: without it GCC compiles every
                # function the training did not reach for size, as if it were
                # never run, which made untrained hot code 1.9x slower.
                set(_flags "-fprofile-use=${GAMEENGINE_PROFILE_PATH}" -fprofile-partial-training
                    -Wno-missing-profile -Werror=coverage-mismatch)
            endif()
        elseif(GAMEENGINE_PGO STREQUAL "GENERATE")
            set(_flags "-fprofile-instr-generate=${GAMEENGINE_PROFILE_PATH}/%m-%p.profraw")
        else()
            # Clang keys profile records by function name, not by object. A
            # program the training never ran still has a main(), which finds
            # the trained programs' main() record with another hash and is
            # reported exactly like a stale profile. So staleness stays a
            # warning here, even under -Werror; pgo_build.py trains and uses
            # in one run, so it never consumes a stale profile.
            set(_flags "-fprofile-instr-use=${GAMEENGINE_PROFILE_PATH}" -Wno-profile-instr-unprofiled
                -Wno-error=profile-instr-out-of-date)
        endif()
        target_compile_options(${target} PRIVATE ${_flags})
        target_link_options(${target} PRIVATE ${_flags})
    endif()
endfunction()
