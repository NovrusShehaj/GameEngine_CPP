# Engine static library (M3-01..M3-09, M4-01, M4-02).
#
# Layering invariants (enforced by CI symbol & include checks):
#  - `core`, `ecs`, and `assets` depend on neither GLFW nor OpenGL.
#  - `GAMEENGINE_HEADLESS=ON` (D-10) omits platform, GL46 RHI, and render
#    sources so the dedicated-server archive contains zero GL or window symbols.
#  - `src/rhi/gl46/` (plus generated `glad.c`) is the ONLY code in the engine
#    permitted to include OpenGL headers or reference `gl*` symbols.

set(GE_CORE_SOURCES
    src/core/log.cpp
    src/core/events.cpp
    src/core/input.cpp
    src/core/Transform.cpp
    src/core/Camera.cpp
    src/core/Scene.cpp
    src/core/asset_path.cpp
    src/core/clock.cpp
    src/core/job_system.cpp
)

set(GE_ECS_SOURCES
    src/ecs/ecs_manager.cpp
)

set(GE_ASSETS_SOURCES
    src/assets/sha256.cpp
    src/assets/asset_guid.cpp
    src/assets/asset_meta.cpp
    src/assets/asset_database.cpp
    src/assets/cooked_formats.cpp
    src/assets/pak_archive.cpp
    src/assets/asset_system.cpp
    src/resources/tga_decoder.cpp
)

set(GE_PLATFORM_SOURCES
    src/core/window.cpp
    src/core/Application.cpp
)

set(GE_RHI_SOURCES
    src/rhi/mock_device.cpp
    src/rhi/gl46/gl46_device.cpp
)

set(GE_RENDER_SOURCES
    src/render/shader_system.cpp
    src/render/mesh.cpp
    src/render/material.cpp
    src/render/ktx_loader.cpp
    src/render/gltf_importer.cpp
    src/render/frame_graph.cpp
    src/render/clustered_lighting.cpp
    src/render/shadow_renderer.cpp
    src/render/ibl_generator.cpp
    src/render/post_processor.cpp
    src/render/render_world.cpp
    src/render/scene_renderer.cpp
    src/render/debug_draw.cpp
    src/render/screenshot.cpp
    src/render/imgui_layer.cpp
)

# Meshoptimizer private OBJECT library (used in both headless and full builds)
if(GE_MESHOPTIMIZER_SOURCE_DIR)
    add_library(ge_meshopt_objs OBJECT
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/allocator.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/clusterizer.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/indexanalyzer.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/indexcodec.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/indexgenerator.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/overdrawoptimizer.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/partition.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/quantization.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/rasterizer.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/simplifier.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/spatialorder.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/stripifier.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/vcacheoptimizer.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/vertexcodec.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/vertexfilter.cpp"
        "${GE_MESHOPTIMIZER_SOURCE_DIR}/src/vfetchoptimizer.cpp"
    )
    target_include_directories(ge_meshopt_objs SYSTEM PRIVATE "${GE_MESHOPTIMIZER_SOURCE_DIR}/src")
    set_target_properties(ge_meshopt_objs PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        POSITION_INDEPENDENT_CODE ON
        C_CLANG_TIDY ""
        CXX_CLANG_TIDY "")
    if(NOT MSVC)
        target_compile_options(ge_meshopt_objs PRIVATE -w)
    endif()
endif()

if(GAMEENGINE_HEADLESS)
    add_library(engine STATIC
        ${GE_CORE_SOURCES}
        ${GE_ECS_SOURCES}
        ${GE_ASSETS_SOURCES}
        src/rhi/mock_device.cpp
        $<$<BOOL:${GE_MESHOPTIMIZER_SOURCE_DIR}>:$<TARGET_OBJECTS:ge_meshopt_objs>>
    )
    target_compile_definitions(engine PUBLIC GE_HEADLESS=1)
else()
    add_library(ge_glad_obj OBJECT
        src/rhi/gl46/glad/glad.c
    )
    target_include_directories(ge_glad_obj PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/gl46/glad"
    )
    set_target_properties(ge_glad_obj PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        C_CLANG_TIDY ""
        CXX_CLANG_TIDY "")
    if(NOT MSVC)
        target_compile_options(ge_glad_obj PRIVATE -w)
    endif()

    set(GE_VENDOR_SOURCES
        src/third_party/stb_impl.cpp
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
        "${imgui_SOURCE_DIR}/imgui.cpp"
        "${imgui_SOURCE_DIR}/imgui_draw.cpp"
        "${imgui_SOURCE_DIR}/imgui_tables.cpp"
        "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
        "${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp"
    )
    if(GE_MIKKTSPACE_SOURCE_DIR)
        list(APPEND GE_VENDOR_SOURCES "${GE_MIKKTSPACE_SOURCE_DIR}/mikktspace.c")
        if(GAMEENGINE_ENABLE_SANITIZERS AND NOT MSVC)
            set_source_files_properties("${GE_MIKKTSPACE_SOURCE_DIR}/mikktspace.c"
                PROPERTIES COMPILE_OPTIONS "-fno-sanitize=shift")
        endif()
    endif()

    add_library(ge_vendor_objs OBJECT ${GE_VENDOR_SOURCES})
    set_target_properties(ge_vendor_objs PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        POSITION_INDEPENDENT_CODE ON
        C_CLANG_TIDY ""
        CXX_CLANG_TIDY "")

    target_include_directories(ge_vendor_objs SYSTEM PRIVATE
        "${GE_STB_INCLUDE_DIR}"
        "${GE_SIMDJSON_DIR}"
        "${GE_SIMDUTF_DIR}"
        "${fastgltf_SOURCE_DIR}/include"
        "${basis_universal_SOURCE_DIR}/transcoder"
        "${basis_universal_SOURCE_DIR}/zstd"
        "${imgui_SOURCE_DIR}"
        "${imgui_SOURCE_DIR}/backends"
    )
    if(GE_MIKKTSPACE_SOURCE_DIR)
        target_include_directories(ge_vendor_objs SYSTEM PRIVATE "${GE_MIKKTSPACE_SOURCE_DIR}")
    elseif(GE_MIKKTSPACE_INCLUDE_DIR)
        target_include_directories(ge_vendor_objs SYSTEM PRIVATE "${GE_MIKKTSPACE_INCLUDE_DIR}")
    endif()

    if(TARGET glfw)
        target_link_libraries(ge_vendor_objs PRIVATE glfw)
    elseif(TARGET glfw::glfw)
        target_link_libraries(ge_vendor_objs PRIVATE glfw::glfw)
    else()
        target_include_directories(ge_vendor_objs SYSTEM PRIVATE ${GLFW3_INCLUDE_DIRS})
    endif()

    target_compile_definitions(ge_vendor_objs PRIVATE
        GLFW_INCLUDE_NONE=1
        IMGUI_DISABLE_OBSOLETE_FUNCTIONS=1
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
        target_compile_options(ge_vendor_objs PRIVATE -w)
    endif()

    add_library(engine STATIC
        ${GE_CORE_SOURCES}
        ${GE_ECS_SOURCES}
        ${GE_ASSETS_SOURCES}
        ${GE_PLATFORM_SOURCES}
        ${GE_RHI_SOURCES}
        ${GE_RENDER_SOURCES}
        $<TARGET_OBJECTS:ge_glad_obj>
        $<TARGET_OBJECTS:ge_vendor_objs>
        $<$<BOOL:${GE_MESHOPTIMIZER_SOURCE_DIR}>:$<TARGET_OBJECTS:ge_meshopt_objs>>
    )
    target_compile_definitions(engine PUBLIC GE_HEADLESS=0)
    target_compile_definitions(engine PRIVATE
        BASISD_SUPPORT_KTX2=1
        BASISD_SUPPORT_KTX2_ZSTD=1
        FASTGLTF_USE_64BIT_FLOAT=0
        IMGUI_DISABLE_OBSOLETE_FUNCTIONS=1
    )

    target_include_directories(engine PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/gl46"
    )
    target_include_directories(engine SYSTEM PRIVATE
        "${GE_STB_INCLUDE_DIR}"
        "${GE_SIMDJSON_DIR}"
        "${GE_SIMDUTF_DIR}"
        "${fastgltf_SOURCE_DIR}/include"
        "${basis_universal_SOURCE_DIR}/transcoder"
        "${imgui_SOURCE_DIR}"
        "${imgui_SOURCE_DIR}/backends"
    )
    if(GE_MIKKTSPACE_SOURCE_DIR)
        target_include_directories(engine SYSTEM PRIVATE "${GE_MIKKTSPACE_SOURCE_DIR}")
    elseif(GE_MIKKTSPACE_INCLUDE_DIR)
        target_include_directories(engine SYSTEM PRIVATE "${GE_MIKKTSPACE_INCLUDE_DIR}")
        target_link_libraries(engine PRIVATE mikktspace)
    endif()
endif()

if(GE_MESHOPTIMIZER_SOURCE_DIR)
    target_include_directories(engine SYSTEM PRIVATE "${GE_MESHOPTIMIZER_SOURCE_DIR}/src")
elseif(GE_MESHOPTIMIZER_INCLUDE_DIR)
    target_include_directories(engine SYSTEM PRIVATE "${GE_MESHOPTIMIZER_INCLUDE_DIR}")
    target_link_libraries(engine PRIVATE meshoptimizer)
endif()

add_library(GameEngine::engine ALIAS engine)

target_include_directories(engine PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

set_target_properties(engine PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON)

gameengine_set_warnings(engine)

if(NOT GAMEENGINE_HEADLESS)
    target_link_libraries(engine PUBLIC OpenGL::GL ${CMAKE_DL_LIBS})

    if(TARGET glfw)
        target_link_libraries(engine PUBLIC glfw)
    elseif(TARGET glfw::glfw)
        target_link_libraries(engine PUBLIC glfw::glfw)
    else()
        target_include_directories(engine SYSTEM PUBLIC ${GLFW3_INCLUDE_DIRS})
        target_link_libraries(engine PUBLIC ${GLFW3_LIBRARIES})
    endif()
endif()

if(TARGET glm::glm)
    target_link_libraries(engine PUBLIC glm::glm)
else()
    target_include_directories(engine SYSTEM PUBLIC ${GLM_INCLUDE_DIR})
endif()
