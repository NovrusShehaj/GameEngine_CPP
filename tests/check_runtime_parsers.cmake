# tests/check_runtime_parsers.cmake (M4-07, D-12)
#
# "The cooker is the only code that parses third-party formats."
#
# Fails when the runtime engine library (libengine.a, every object in it,
# defined OR referenced) contains a symbol of a third-party source-format
# parser, or when any engine source/header includes one of their headers:
#   fastgltf (glTF/GLB), simdjson/simdutf (fastgltf's JSON), Basis Universal
#   (KTX2), zstd (KTX2 supercompression), stb_image decoders (PNG/JPEG/TGA/
#   BMP/HDR), the TGA decoder and the WAV decoder.
# stb_image_write (screenshots) is allowed: it writes, it does not parse.

cmake_policy(SET CMP0007 NEW)
find_program(NM_EXECUTABLE nm)
if(NOT NM_EXECUTABLE)
    message(FATAL_ERROR "nm not found; cannot verify runtime parser isolation")
endif()
if(NOT EXISTS "${ENGINE_LIBRARY}")
    message(FATAL_ERROR "engine library not found: ${ENGINE_LIBRARY}")
endif()

execute_process(
    COMMAND "${NM_EXECUTABLE}" -C "${ENGINE_LIBRARY}"
    OUTPUT_VARIABLE NM_OUT
    ERROR_VARIABLE NM_ERR
    RESULT_VARIABLE NM_RES)
if(NOT NM_RES EQUAL 0)
    message(FATAL_ERROR "nm failed on ${ENGINE_LIBRARY}: ${NM_ERR}")
endif()

set(FORBIDDEN_SYMBOL_PATTERNS
    "fastgltf::"
    "simdjson::"
    "simdutf::"
    "basist::"
    "ZSTD_"
    "stbi_load"
    "stbi_info"
    "stbi__load"
    "stbi__png_"
    "stbi__jpeg"
    "stbi__tga_"
    "stbi__hdr_"
    "stbi__bmp_"
    "stbi__psd_"
    "stbi__gif_"
    "decodeTga"
    "decodeWavToCookedAudio"
    "GltfImporter"
    "loadKtx2From"
    "loadImageTextureFrom")

set(VIOLATIONS "")
string(LENGTH "${NM_OUT}" NM_BYTES)
foreach(PATTERN IN LISTS FORBIDDEN_SYMBOL_PATTERNS)
    string(FIND "${NM_OUT}" "${PATTERN}" POS)
    if(NOT POS EQUAL -1)
        string(REGEX MATCHALL "[^\n]*${PATTERN}[^\n]*" HITS "${NM_OUT}")
        list(LENGTH HITS HIT_COUNT)
        list(GET HITS 0 FIRST_HIT)
        string(APPEND VIOLATIONS "\n  ${HIT_COUNT} symbol(s) matching '${PATTERN}', e.g. ${FIRST_HIT}")
    endif()
endforeach()

file(GLOB_RECURSE ENGINE_SOURCES
    "${ENGINE_SOURCE_DIR}/include/*.h"
    "${ENGINE_SOURCE_DIR}/include/*.inl"
    "${ENGINE_SOURCE_DIR}/src/*.cpp"
    "${ENGINE_SOURCE_DIR}/src/*.h")
set(FORBIDDEN_INCLUDE_REGEX
    "#[ \t]*include[ \t]*[<\"](fastgltf/|simdjson|simdutf|basisu_|zstd|stb_image\\.h|importers/)")
set(SCANNED 0)
foreach(SRC IN LISTS ENGINE_SOURCES)
    if(SRC MATCHES "/glad/")
        continue()
    endif()
    math(EXPR SCANNED "${SCANNED} + 1")
    file(STRINGS "${SRC}" INCLUDES REGEX "${FORBIDDEN_INCLUDE_REGEX}")
    if(INCLUDES)
        string(APPEND VIOLATIONS "\n  include in ${SRC}: ${INCLUDES}")
    endif()
endforeach()

if(VIOLATIONS)
    message(FATAL_ERROR "Third-party source-format parsers found in the runtime engine:${VIOLATIONS}")
endif()
message(STATUS "Verified ${NM_BYTES} bytes of nm output for ${ENGINE_LIBRARY} and ${SCANNED} engine "
               "sources: no third-party source-format parser in the runtime.")
