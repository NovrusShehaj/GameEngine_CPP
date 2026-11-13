# tools/gecook/CMakeLists.txt (M4-02, D-12)
# Builds `gecook_lib` (reusable in-process cooker library for CLI & tests) and
# the standalone `gecook` command-line asset cooker executable.

set(GECOOK_HEADLESS_VENDOR_OBJS "")
if(GAMEENGINE_HEADLESS)
    # In headless builds `libengine.a` omits third-party authoring parsers to
    # keep the dedicated server lean (D-10, D-12). Compile them privately here
    # for `gecook`.
    set(GECOOK_VENDOR_SOURCES
        "${CMAKE_SOURCE_DIR}/engine/src/third_party/stb_impl.cpp"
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
    if(GE_MIKKTSPACE_SOURCE_DIR)
        list(APPEND GECOOK_VENDOR_SOURCES "${GE_MIKKTSPACE_SOURCE_DIR}/mikktspace.c")
        if(GAMEENGINE_ENABLE_SANITIZERS AND NOT MSVC)
            set_source_files_properties("${GE_MIKKTSPACE_SOURCE_DIR}/mikktspace.c"
                PROPERTIES COMPILE_OPTIONS "-fno-sanitize=shift")
        endif()
    endif()

    add_library(gecook_headless_vendor_objs OBJECT ${GECOOK_VENDOR_SOURCES})
    set_target_properties(gecook_headless_vendor_objs PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        POSITION_INDEPENDENT_CODE ON
        C_CLANG_TIDY ""
        CXX_CLANG_TIDY "")
    target_include_directories(gecook_headless_vendor_objs SYSTEM PRIVATE
        "${GE_STB_INCLUDE_DIR}"
        "${GE_SIMDJSON_DIR}"
        "${GE_SIMDUTF_DIR}"
        "${fastgltf_SOURCE_DIR}/include"
        "${basis_universal_SOURCE_DIR}/transcoder"
        "${basis_universal_SOURCE_DIR}/zstd"
    )
    if(GE_MIKKTSPACE_SOURCE_DIR)
        target_include_directories(gecook_headless_vendor_objs SYSTEM PRIVATE "${GE_MIKKTSPACE_SOURCE_DIR}")
    elseif(GE_MIKKTSPACE_INCLUDE_DIR)
        target_include_directories(gecook_headless_vendor_objs SYSTEM PRIVATE "${GE_MIKKTSPACE_INCLUDE_DIR}")
    endif()
    target_compile_definitions(gecook_headless_vendor_objs PRIVATE
        FASTGLTF_USE_64BIT_FLOAT=0
        BASISD_SUPPORT_KTX2=1
        BASISD_SUPPORT_KTX2_ZSTD=1
        SIMDUTF_FEATURE_BASE64=1
        SIMDUTF_FEATURE_DETECT_ENCODING=0
        SIMDUTF_FEATURE_ASCII=0
        SIMDUTF_FEATURE_LATIN1=0
        SIMDUTF_FEATURE_UTF8=0
        SIMDUTF_FEATURE_UTF16=0
        SIMDUTF_FEATURE_UTF32=0
    )
    if(NOT MSVC)
        target_compile_options(gecook_headless_vendor_objs PRIVATE -w)
    endif()
    set(GECOOK_HEADLESS_VENDOR_OBJS $<TARGET_OBJECTS:gecook_headless_vendor_objs>)
endif()

add_library(gecook_lib STATIC
    src/cooker.cpp
    ${GECOOK_HEADLESS_VENDOR_OBJS}
)
add_library(GameEngine::gecook_lib ALIAS gecook_lib)

target_include_directories(gecook_lib PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_include_directories(gecook_lib SYSTEM PRIVATE
    "${GE_STB_INCLUDE_DIR}"
    "${GE_SIMDJSON_DIR}"
    "${GE_SIMDUTF_DIR}"
    "${fastgltf_SOURCE_DIR}/include"
    "${basis_universal_SOURCE_DIR}/transcoder"
)
if(GE_MIKKTSPACE_SOURCE_DIR)
    target_include_directories(gecook_lib SYSTEM PRIVATE "${GE_MIKKTSPACE_SOURCE_DIR}")
elseif(GE_MIKKTSPACE_INCLUDE_DIR)
    target_include_directories(gecook_lib SYSTEM PRIVATE "${GE_MIKKTSPACE_INCLUDE_DIR}")
endif()

target_compile_definitions(gecook_lib PRIVATE
    BASISD_SUPPORT_KTX2=1
    BASISD_SUPPORT_KTX2_ZSTD=1
    FASTGLTF_USE_64BIT_FLOAT=0
)
target_link_libraries(gecook_lib PUBLIC GameEngine::engine)
gameengine_set_warnings(gecook_lib)

add_executable(gecook src/main.cpp)
target_link_libraries(gecook PRIVATE GameEngine::gecook_lib)
gameengine_set_warnings(gecook)

install(TARGETS gecook RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
