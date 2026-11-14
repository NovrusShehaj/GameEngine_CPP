# tools/importers/CMakeLists.txt (M4-07, D-12)
#
# GameEngine::importers: every parser for third-party source formats (glTF/GLB,
# PNG/JPEG/TGA/BMP/HDR/KTX2, WAV). Linked by gecook, geeditor, tests and
# fuzzers; never by libengine, so the shipped runtime cannot parse untrusted
# source data (the `runtime_parser_isolation` test enforces this).

set(GE_IMPORTER_VENDOR_SOURCES
    src/stb_image_impl.cpp
    "${GE_SIMDJSON_DIR}/simdjson.cpp"
    "${GE_SIMDUTF_DIR}/simdutf.cpp"
    "${fastgltf_SOURCE_DIR}/src/base64.cpp"
    "${fastgltf_SOURCE_DIR}/src/crc32.cpp"
    "${fastgltf_SOURCE_DIR}/src/exporter.cpp"
    "${fastgltf_SOURCE_DIR}/src/io.cpp"
    "${fastgltf_SOURCE_DIR}/src/parser.cpp"
    "${fastgltf_SOURCE_DIR}/src/uri.cpp"
    "${fastgltf_SOURCE_DIR}/src/validate.cpp"
    "${basis_universal_SOURCE_DIR}/transcoder/basisu_transcoder.cpp"
    "${basis_universal_SOURCE_DIR}/zstd/zstddeclib.c"
)
# MikkTSpace is part of the windowed engine (procedural mesh tangents); the
# headless engine has no renderer, so headless cooker builds compile it here.
if(GAMEENGINE_HEADLESS AND GE_MIKKTSPACE_SOURCE_DIR)
    list(APPEND GE_IMPORTER_VENDOR_SOURCES "${GE_MIKKTSPACE_SOURCE_DIR}/mikktspace.c")
    if(GAMEENGINE_ENABLE_SANITIZERS AND NOT MSVC)
        set_source_files_properties("${GE_MIKKTSPACE_SOURCE_DIR}/mikktspace.c"
            PROPERTIES COMPILE_OPTIONS "-fno-sanitize=shift")
    endif()
endif()

add_library(ge_importer_vendor_objs OBJECT ${GE_IMPORTER_VENDOR_SOURCES})
set_target_properties(ge_importer_vendor_objs PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
    C_CLANG_TIDY ""
    CXX_CLANG_TIDY "")
target_include_directories(ge_importer_vendor_objs SYSTEM PRIVATE
    "${GE_STB_INCLUDE_DIR}"
    "${GE_SIMDJSON_DIR}"
    "${GE_SIMDUTF_DIR}"
    "${fastgltf_SOURCE_DIR}/include"
    "${basis_universal_SOURCE_DIR}/transcoder"
    "${basis_universal_SOURCE_DIR}/zstd"
)
if(GE_MIKKTSPACE_SOURCE_DIR)
    target_include_directories(ge_importer_vendor_objs SYSTEM PRIVATE "${GE_MIKKTSPACE_SOURCE_DIR}")
endif()
set(GE_IMPORTER_DEFINITIONS
    FASTGLTF_USE_64BIT_FLOAT=0
    BASISD_SUPPORT_KTX2=1
    BASISD_SUPPORT_KTX2_ZSTD=1
)
target_compile_definitions(ge_importer_vendor_objs PRIVATE
    ${GE_IMPORTER_DEFINITIONS}
    SIMDUTF_FEATURE_BASE64=1
    SIMDUTF_FEATURE_DETECT_ENCODING=0
    SIMDUTF_FEATURE_ASCII=0
    SIMDUTF_FEATURE_LATIN1=0
    SIMDUTF_FEATURE_UTF8=0
    SIMDUTF_FEATURE_UTF16=0
    SIMDUTF_FEATURE_UTF32=0
)
if(NOT MSVC)
    target_compile_options(ge_importer_vendor_objs PRIVATE -w)
endif()

set(GE_IMPORTER_SOURCES
    src/tga_decoder.cpp
    src/wav_import.cpp
)
if(NOT GAMEENGINE_HEADLESS)
    # GPU-uploading importers (editor previews, tests); CPU decoding for the
    # cooker is available in headless builds too.
    list(APPEND GE_IMPORTER_SOURCES
        src/image_import.cpp
        src/gltf_importer.cpp)
endif()

# M5-04: the ozz offline builders live here, not in libengine. They are the
# only code that turns source animation data into a runtime skeleton/clip, so
# they belong on the tools side of the D-12 boundary alongside the glTF and
# image importers. The tests link this library, which is how the animation
# suite can build its fixtures.
set(GE_ANIMATION_BUILDER_SOURCES
    "${CMAKE_SOURCE_DIR}/engine/src/animation/animation_builders.cpp")

add_library(ge_importers STATIC
    ${GE_IMPORTER_SOURCES}
    ${GE_ANIMATION_BUILDER_SOURCES}
    $<TARGET_OBJECTS:ge_importer_vendor_objs>
)
add_library(GameEngine::importers ALIAS ge_importers)
target_include_directories(ge_importers PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_include_directories(ge_importers SYSTEM PUBLIC
    "${GE_STB_INCLUDE_DIR}"
    "${GE_SIMDJSON_DIR}"
    "${fastgltf_SOURCE_DIR}/include"
    "${basis_universal_SOURCE_DIR}/transcoder"
)
target_compile_definitions(ge_importers PUBLIC ${GE_IMPORTER_DEFINITIONS})
target_link_libraries(ge_importers PUBLIC GameEngine::engine)
if(TARGET ozz_animation_offline)
    target_link_libraries(ge_importers PRIVATE ozz_animation_offline)
    target_include_directories(ge_importers SYSTEM PRIVATE
        $<TARGET_PROPERTY:ozz_animation_offline,INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_definitions(ge_importers PRIVATE
        $<TARGET_PROPERTY:ozz_animation_offline,INTERFACE_COMPILE_DEFINITIONS>)
endif()
set_target_properties(ge_importers PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON)
gameengine_set_warnings(ge_importers)
