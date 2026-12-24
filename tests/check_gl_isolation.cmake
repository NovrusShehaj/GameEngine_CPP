# tests/check_gl_isolation.cmake
# Automated binary symbol audit for M3 Exit Gate:
#   "no GL symbol referenced outside rhi/gl46"
#
# Scans every compiled `.o` object file of `engine` (excluding `rhi/gl46` and
# generated `glad.c`) with `nm -u` and fails if any object references `gl[A-Z]*`,
# `glad_gl*`, or `glX*`.

find_program(NM_EXECUTABLE nm)
if(NOT NM_EXECUTABLE)
    message(FATAL_ERROR "nm utility not found; cannot verify GL symbol isolation")
endif()

file(GLOB_RECURSE ENGINE_OBJECTS "${ENGINE_BUILD_DIR}/CMakeFiles/engine.dir/*.o")
if(NOT ENGINE_OBJECTS)
    message(FATAL_ERROR "No compiled engine object files found under ${ENGINE_BUILD_DIR}")
endif()

set(CHECKED_COUNT 0)
set(VIOLATIONS "")

foreach(OBJ IN LISTS ENGINE_OBJECTS)
    if(OBJ MATCHES "src/rhi/gl46/")
        continue()
    endif()
    math(EXPR CHECKED_COUNT "${CHECKED_COUNT} + 1")

    execute_process(
        COMMAND "${NM_EXECUTABLE}" -u "${OBJ}"
        OUTPUT_VARIABLE NM_OUT
        RESULT_VARIABLE NM_RES
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    if(NOT NM_RES EQUAL 0)
        message(FATAL_ERROR "nm failed on ${OBJ}")
    endif()

    string(REGEX MATCHALL "(^|\n)[ \t]*U[ \t]+(gl[A-Z][A-Za-z0-9_]*|glad_gl[A-Za-z0-9_]*|glX[A-Za-z0-9_]*)" MATCHES "${NM_OUT}")
    if(MATCHES)
        string(APPEND VIOLATIONS "\n  ${OBJ}: ${MATCHES}")
    endif()
endforeach()

if(VIOLATIONS)
    message(FATAL_ERROR "GL symbols referenced outside rhi/gl46:${VIOLATIONS}")
endif()

message(STATUS "Verified ${CHECKED_COUNT} engine object files outside rhi/gl46: zero GL symbol references.")
