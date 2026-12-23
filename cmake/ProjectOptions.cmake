# Project-wide build options: warnings, sanitizers, language level (M1-17).
#
# Warnings are applied per target with `gameengine_set_warnings(target)`. They
# must be PRIVATE compile options, not an INTERFACE library the engine links:
# linking an INTERFACE target into an exported static library drags that target
# into the export set, and every downstream consumer would then inherit the
# project's warning flags. Downstream consumers inherit nothing from here.

include_guard(GLOBAL)

function(gameengine_set_warnings target)
    gameengine_shipping_target(${target})
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /Zc:__cplusplus)
        # windows.h (included by ENet, among others) defines min and max as
        # macros, which breaks std::min, std::max and numeric_limits<>::max().
        target_compile_definitions(${target} PRIVATE NOMINMAX)
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wnon-virtual-dtor
            -Wold-style-cast -Wcast-align -Wunused -Woverloaded-virtual
            -Wnull-dereference -Wdouble-promotion -Wformat=2)
    endif()

    if(GAMEENGINE_WARNINGS_AS_ERRORS)
        if(MSVC)
            target_compile_options(${target} PRIVATE /WX)
        else()
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()

# Sanitizers are a project-wide *build* setting: every project target must be
# instrumented and linked with the runtime, so these cannot live in
# gameengine_set_warnings(). Never exported to consumers.
function(gameengine_configure_sanitizers)
    # Fuzz builds (M4-07) instrument every project and vendor target for
    # libFuzzer coverage, not just the harness: without this the engine code
    # under test is invisible to the fuzzer and mutation is blind.
    if(GAMEENGINE_BUILD_FUZZERS)
        if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            message(FATAL_ERROR "GAMEENGINE_BUILD_FUZZERS requires Clang (libFuzzer).")
        endif()
        add_compile_options(-fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer
                            -fno-sanitize-recover=undefined)
        add_link_options(-fsanitize=address,undefined)
        return()
    endif()

    if(NOT GAMEENGINE_ENABLE_SANITIZERS)
        return()
    endif()

    if(MSVC)
        message(FATAL_ERROR
            "GAMEENGINE_ENABLE_SANITIZERS is not supported with MSVC in this project. "
            "Use an ASan-capable toolchain (GCC or Clang) on Linux.")
    endif()

    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer
                        -fno-sanitize-recover=undefined)
    add_link_options(-fsanitize=address,undefined)
endfunction()

# Shared language settings for project targets. Applied through the target's
# own properties so nothing leaks into consumers through the export set.
function(gameengine_configure_standard)
    add_compile_definitions(
        $<$<CONFIG:Debug>:GE_DEBUG=1>
        $<$<NOT:$<CONFIG:Debug>>:GE_DEBUG=0>)
endfunction()
