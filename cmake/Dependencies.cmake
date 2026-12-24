# Third-party dependency resolution and CPM pinning (D-07, D-08, D-09, D-12).
#
# Policy:
# - When GAMEENGINE_USE_SYSTEM_DEPS=ON, system-installed CMake/pkg-config
#   packages are tried first.
# - Otherwise (or if a system package is absent when GAMEENGINE_USE_SYSTEM_DEPS
#   is OFF), exact upstream tags/commits are fetched reproducibly via CPM.cmake.
# - Internal engine vendor code is compiled into private OBJECT libraries and
#   folded directly into `libengine.a`, so `install(TARGETS engine ...)` never
#   drags internal vendor targets into downstream consumers' export sets.

include_guard(GLOBAL)

if(NOT DEFINED CPM_SOURCE_CACHE AND NOT DEFINED ENV{CPM_SOURCE_CACHE})
    set(CPM_SOURCE_CACHE "${CMAKE_SOURCE_DIR}/.cpmcache" CACHE PATH "CPM source cache")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/CPM.cmake")

# ---------------------------------------------------------------------------
# 1. OpenGL + GLFW (non-headless only)
# ---------------------------------------------------------------------------
if(NOT GAMEENGINE_HEADLESS)
    find_package(OpenGL REQUIRED)

    find_package(glfw3 3.3 QUIET)
    if(NOT glfw3_FOUND)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(GLFW3 QUIET glfw3>=3.3)
        endif()
    endif()

    if(NOT glfw3_FOUND AND NOT GLFW3_FOUND)
        CPMAddPackage(
            NAME glfw
            GITHUB_REPOSITORY glfw/glfw
            GIT_TAG 3.4
            GIT_SHALLOW TRUE
            OPTIONS
                "GLFW_BUILD_DOCS OFF"
                "GLFW_BUILD_TESTS OFF"
                "GLFW_BUILD_EXAMPLES OFF"
                "GLFW_INSTALL OFF"
        )
    endif()
endif()

# ---------------------------------------------------------------------------
# 2. GLM (always required, including headless)
# ---------------------------------------------------------------------------
find_package(glm 0.9.9 QUIET)
if(NOT glm_FOUND AND NOT TARGET glm::glm)
    find_path(GLM_INCLUDE_DIR glm/glm.hpp
        HINTS ENV GLM_ROOT
        PATH_SUFFIXES include)
    if(NOT GLM_INCLUDE_DIR)
        CPMAddPackage(
            NAME glm
            GITHUB_REPOSITORY g-truc/glm
            GIT_TAG 1.0.1
            GIT_SHALLOW TRUE
            DOWNLOAD_ONLY YES
        )
        set(GLM_INCLUDE_DIR "${glm_SOURCE_DIR}")
    endif()
endif()

# ---------------------------------------------------------------------------
# 3. Pure-CPU Asset Import & Cooking Middleware (M3-03, M4-02, D-07, D-08, D-12)
#    Available in both full and headless builds so `gecook` works headless.
# ---------------------------------------------------------------------------

# 3a. meshoptimizer v1.0.1 — MIT
if(GAMEENGINE_USE_SYSTEM_DEPS)
    find_path(GE_MESHOPTIMIZER_INCLUDE_DIR meshoptimizer.h)
endif()
if(NOT GE_MESHOPTIMIZER_INCLUDE_DIR)
    CPMAddPackage(
        NAME meshoptimizer
        GITHUB_REPOSITORY zeux/meshoptimizer
        GIT_TAG v1.0.1
        GIT_SHALLOW TRUE
        DOWNLOAD_ONLY YES
    )
    set(GE_MESHOPTIMIZER_SOURCE_DIR "${meshoptimizer_SOURCE_DIR}")
endif()

# 3b. stb (stb_image.h + stb_image_write.h) — MIT / Public Domain
if(GAMEENGINE_USE_SYSTEM_DEPS)
    find_path(GE_STB_INCLUDE_DIR stb_image.h PATH_SUFFIXES stb)
endif()
if(NOT GE_STB_INCLUDE_DIR)
    CPMAddPackage(
        NAME stb
        GITHUB_REPOSITORY nothings/stb
        GIT_TAG 9600522de53973336fa033a289858a4354cbb04c
        DOWNLOAD_ONLY YES
    )
    set(GE_STB_INCLUDE_DIR "${stb_SOURCE_DIR}")
endif()

# 3c. MikkTSpace — Zlib
if(GAMEENGINE_USE_SYSTEM_DEPS)
    find_path(GE_MIKKTSPACE_INCLUDE_DIR mikktspace.h)
endif()
if(NOT GE_MIKKTSPACE_INCLUDE_DIR)
    CPMAddPackage(
        NAME mikktspace
        GITHUB_REPOSITORY mmikk/MikkTSpace
        GIT_TAG 3e895b49d05ea07e4c2133156cfa94369e19e409
        DOWNLOAD_ONLY YES
    )
    set(GE_MIKKTSPACE_SOURCE_DIR "${mikktspace_SOURCE_DIR}")
endif()

# 3d. fastgltf v1.0.1 (+ pinned single-file simdjson 5.1.0 & simdutf 9.3.3) — MIT
CPMAddPackage(
    NAME fastgltf
    GITHUB_REPOSITORY spnda/fastgltf
    GIT_TAG v1.0.1
    GIT_SHALLOW TRUE
    DOWNLOAD_ONLY YES
)
set(GE_SIMDJSON_DIR "${CPM_SOURCE_CACHE}/simdjson/v5.1.0")
if(NOT CPM_SOURCE_CACHE)
    set(GE_SIMDJSON_DIR "${CMAKE_BINARY_DIR}/_deps/simdjson-v5.1.0")
endif()
file(MAKE_DIRECTORY "${GE_SIMDJSON_DIR}")
if(NOT EXISTS "${GE_SIMDJSON_DIR}/simdjson.h")
    file(DOWNLOAD
        "https://github.com/simdjson/simdjson/releases/download/v5.1.0/simdjson.h"
        "${GE_SIMDJSON_DIR}/simdjson.h"
        EXPECTED_HASH SHA256=ca53ddca5f927b993ded4225b8fd85f18f9374e70e4f2d56376f42d661ff010a
        TLS_VERIFY ON)
endif()
if(NOT EXISTS "${GE_SIMDJSON_DIR}/simdjson.cpp")
    file(DOWNLOAD
        "https://github.com/simdjson/simdjson/releases/download/v5.1.0/simdjson.cpp"
        "${GE_SIMDJSON_DIR}/simdjson.cpp"
        EXPECTED_HASH SHA256=0652d8dd436b210a8840267cbd0bb4c1908f6551790e7dcd543412ba54b002c9
        TLS_VERIFY ON)
endif()

set(GE_SIMDUTF_DIR "${CPM_SOURCE_CACHE}/simdutf/v9.3.3")
if(NOT CPM_SOURCE_CACHE)
    set(GE_SIMDUTF_DIR "${CMAKE_BINARY_DIR}/_deps/simdutf-v9.3.3")
endif()
file(MAKE_DIRECTORY "${GE_SIMDUTF_DIR}")
if(NOT EXISTS "${GE_SIMDUTF_DIR}/simdutf.h")
    file(DOWNLOAD
        "https://github.com/simdutf/simdutf/releases/download/v9.3.3/simdutf.h"
        "${GE_SIMDUTF_DIR}/simdutf.h"
        EXPECTED_HASH SHA256=90d39faf26030d18a6caec00b34a09ca4855804e7c2a9d59bf93d5d506347486
        TLS_VERIFY ON)
endif()
if(NOT EXISTS "${GE_SIMDUTF_DIR}/simdutf.cpp")
    file(DOWNLOAD
        "https://github.com/simdutf/simdutf/releases/download/v9.3.3/simdutf.cpp"
        "${GE_SIMDUTF_DIR}/simdutf.cpp"
        EXPECTED_HASH SHA256=566033aa28edfaaa12aff8dfcfc720bc0dea0af1c0a0462bbd903c4cba1814b7
        TLS_VERIFY ON)
endif()

# 3e. Basis Universal v2_50 (KTX2 UASTC/ETC1S -> BC7/BC5 transcoder + zstd) — Apache-2.0
CPMAddPackage(
    NAME basis_universal
    GITHUB_REPOSITORY BinomialLLC/basis_universal
    GIT_TAG v2_50
    GIT_SHALLOW TRUE
    DOWNLOAD_ONLY YES
)

# ---------------------------------------------------------------------------
# 4. M5 Gameplay Runtime Middleware (D-07)
#    Physics, animation and audio. Jolt, ozz and miniaudio are required by the
#    headless dedicated server too (D-10): a server simulates physics and
#    animation and plays no audio, but it must link the same gameplay code.
# ---------------------------------------------------------------------------

# 4a. Jolt Physics v5.6.0 — MIT.
#
# Only `Jolt/Jolt.cmake` is included, never `Build/CMakeLists.txt`. The latter
# appends `-Werror`, `-fno-rtti` and `-fno-exceptions` to the *global*
# CMAKE_CXX_FLAGS, which would then apply to every engine target. Jolt.cmake
# defines the `Jolt` target and reads its options on its own.
#
# CROSS_PLATFORM_DETERMINISTIC is ON: M5-01 requires deterministic stepping in
# headless builds, and this is the switch that makes Jolt's float maths
# reproducible across compilers (it disables FMA contraction and selects the
# deterministic SIMD paths).
set(JPH_USE_DX12 OFF CACHE BOOL "" FORCE)
set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
set(JPH_USE_MTL OFF CACHE BOOL "" FORCE)
set(JPH_USE_CPU_COMPUTE ON CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(CPP_EXCEPTIONS_ENABLED ON CACHE BOOL "" FORCE)
set(CPP_RTTI_ENABLED ON CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(CROSS_PLATFORM_DETERMINISTIC ON CACHE BOOL "" FORCE)
set(USE_STD_VECTOR ON CACHE BOOL "" FORCE)
set(DISABLE_CUSTOM_ALLOCATOR ON CACHE BOOL "" FORCE)
set(OBJECT_LAYER_BITS 32 CACHE STRING "" FORCE)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE ON CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)

CPMAddPackage(
    NAME JoltPhysics
    GITHUB_REPOSITORY jrouwe/JoltPhysics
    GIT_TAG v5.6.0
    GIT_SHALLOW TRUE
    DOWNLOAD_ONLY YES
)
if(JoltPhysics_SOURCE_DIR)
    set(GE_JOLT_SOURCE_DIR "${JoltPhysics_SOURCE_DIR}" CACHE INTERNAL "Jolt Physics source root")
    set(PHYSICS_REPO_ROOT "${JoltPhysics_SOURCE_DIR}")
    include("${JoltPhysics_SOURCE_DIR}/Jolt/Jolt.cmake")
    # Jolt.cmake sets CMAKE_CXX_STANDARD 17 in the *including* scope, which
    # would silently downgrade every target defined after this point. Restore
    # the project's C++20 immediately.
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    # Jolt is vendored: its own warnings must never fail this project's build.
    if(TARGET Jolt)
        if(NOT MSVC)
            target_compile_options(Jolt PRIVATE -w)
        endif()
        set_target_properties(Jolt PROPERTIES
            CXX_CLANG_TIDY ""
            POSITION_INDEPENDENT_CODE ON)
    endif()
endif()

# 4b. miniaudio 0.11.26 — MIT / Public Domain (single header, no CMake target).
#     Compiled into a private OBJECT library so it never enters the export set.
CPMAddPackage(
    NAME miniaudio
    GITHUB_REPOSITORY mackron/miniaudio
    GIT_TAG 0.11.26
    GIT_SHALLOW TRUE
    DOWNLOAD_ONLY YES
)
if(miniaudio_SOURCE_DIR)
    set(GE_MINIAUDIO_INCLUDE_DIR "${miniaudio_SOURCE_DIR}" CACHE INTERNAL "miniaudio headers")
endif()

# 4c. ozz-animation 0.17.0 — MIT. Runtime libraries only (ozz_base,
#     ozz_geometry, ozz_animation); the offline FBX/glTF tooling and samples are
#     off, since the cooker is the only thing that parses third-party formats
#     (D-12).
set(ozz_build_tools OFF CACHE BOOL "" FORCE)
set(ozz_build_fbx OFF CACHE BOOL "" FORCE)
set(ozz_build_gltf OFF CACHE BOOL "" FORCE)
set(ozz_build_data OFF CACHE BOOL "" FORCE)
set(ozz_build_samples OFF CACHE BOOL "" FORCE)
set(ozz_build_howtos OFF CACHE BOOL "" FORCE)
set(ozz_build_tests OFF CACHE BOOL "" FORCE)
set(ozz_build_postfix OFF CACHE BOOL "" FORCE)
# ozz picks the static MSVC runtime (/MT) unless told otherwise; every other
# target uses CMake's default DLL runtime (/MD), and mixing them fails the
# Windows link (LNK2038 RuntimeLibrary mismatch, LNK2005 in ozz_base).
set(ozz_build_msvc_rt_dll ON CACHE BOOL "" FORCE)
CPMAddPackage(
    NAME ozz-animation
    GITHUB_REPOSITORY guillaumeblanc/ozz-animation
    GIT_TAG 0.17.0
    GIT_SHALLOW TRUE
    DOWNLOAD_ONLY YES
)
if(ozz-animation_SOURCE_DIR)
    set(GE_OZZ_SOURCE_DIR "${ozz-animation_SOURCE_DIR}" CACHE INTERNAL "ozz-animation source root")
    # ozz's compiler_settings.cmake sets CMAKE_COMPILE_WARNING_AS_ERROR ON and
    # CMAKE_CXX_STANDARD 17 in the including scope. Save and restore both so
    # vendored middleware cannot change how this project compiles.
    set(_ge_saved_cxx_standard "${CMAKE_CXX_STANDARD}")
    set(_ge_saved_warning_as_error "${CMAKE_COMPILE_WARNING_AS_ERROR}")
    add_subdirectory("${ozz-animation_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/_deps/ozz-build" EXCLUDE_FROM_ALL)
    set(CMAKE_CXX_STANDARD "${_ge_saved_cxx_standard}")
    set(CMAKE_COMPILE_WARNING_AS_ERROR "${_ge_saved_warning_as_error}")
    foreach(ozz_target ozz_base ozz_geometry ozz_animation ozz_animation_offline)
        if(TARGET ${ozz_target})
            if(NOT MSVC)
                target_compile_options(${ozz_target} PRIVATE -w)
            endif()
            set_target_properties(${ozz_target} PROPERTIES CXX_CLANG_TIDY "")
        endif()
    endforeach()
endif()

# ---------------------------------------------------------------------------
# 5. Windowed UI Middleware (non-headless only)
# ---------------------------------------------------------------------------
if(NOT GAMEENGINE_HEADLESS)
    # 5a. Dear ImGui v1.93.0, docking branch — MIT. The docking tag is the same
    # release plus DockSpace/DockBuilder, which the editor shell needs (M4-05).
    CPMAddPackage(
        NAME imgui
        GITHUB_REPOSITORY ocornut/imgui
        GIT_TAG v1.93.0-docking
        GIT_SHALLOW TRUE
        DOWNLOAD_ONLY YES
    )
    set(GE_IMGUI_INCLUDE_DIR "${imgui_SOURCE_DIR}" CACHE INTERNAL "Dear ImGui headers for tools")

    # 5b. RmlUi 6.3 — MIT. Game UI (M5-07): HUD, menus, settings screens.
    #     Renders through the engine RHI via a custom RenderInterface, so the
    #     GL2/GL3 sample backends are not built. FreeType is the font engine
    #     (font rendering is an M5-07 requirement).
    find_package(Freetype REQUIRED)
    set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
    set(RMLUI_FONT_ENGINE freetype CACHE STRING "" FORCE)
    set(RMLUI_PRECOMPILED_HEADERS OFF CACHE BOOL "" FORCE)
    set(RMLUI_COMPILER_OPTIONS OFF CACHE BOOL "" FORCE)
    set(RMLUI_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
    set(RMLUI_THIRDPARTY_CONTAINERS ON CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    CPMAddPackage(
        NAME RmlUi
        GITHUB_REPOSITORY mikke89/RmlUi
        GIT_TAG 6.3
        GIT_SHALLOW TRUE
        DOWNLOAD_ONLY YES
    )
    if(RmlUi_SOURCE_DIR)
        set(GE_RMLUI_SOURCE_DIR "${RmlUi_SOURCE_DIR}" CACHE INTERNAL "RmlUi source root")
        add_subdirectory("${RmlUi_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/_deps/rmlui-build" EXCLUDE_FROM_ALL)
        if(TARGET rmlui_core)
            if(NOT MSVC)
                target_compile_options(rmlui_core PRIVATE -w)
            endif()
            set_target_properties(rmlui_core PROPERTIES CXX_CLANG_TIDY "")
        endif()
    endif()
endif()

# M6: ENet 1.3.18 (MIT), private transport; OpenSSL 3 supplies audited AEAD,
# HMAC and CSPRNG primitives. OpenSSL is supplied by the platform SDK.
find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto)
CPMAddPackage(NAME enet GITHUB_REPOSITORY lsalzman/enet
    GIT_TAG 2662c0de09e36f2a2030ccc2c528a3e4c9e8138a DOWNLOAD_ONLY YES)
set(GE_ENET_SOURCE_DIR "${enet_SOURCE_DIR}")

# M7-08: Recast/Detour v1.6.0 (Zlib). The runtime only uses Detour queries;
# Recast is linked too because the cooker/editor bakes tiles in-process. The
# sources are compiled into a private OBJECT library below, so the vendored
# targets never enter the installed export set.
CPMAddPackage(NAME recastnavigation GITHUB_REPOSITORY recastnavigation/recastnavigation
    GIT_TAG v1.6.0 GIT_SHALLOW TRUE DOWNLOAD_ONLY YES)
if(recastnavigation_SOURCE_DIR)
    set(GE_RECAST_SOURCE_DIR "${recastnavigation_SOURCE_DIR}" CACHE INTERNAL "Recast/Detour source root")
endif()

# M8-07: Lua 5.4.7 (MIT) for sandboxed server mods. Compiled as C++ into a
# private OBJECT library, so a script error unwinds C++ frames with exceptions
# rather than longjmp, and no Lua header reaches a public engine header.
CPMAddPackage(NAME lua GITHUB_REPOSITORY lua/lua GIT_TAG v5.4.7 GIT_SHALLOW TRUE DOWNLOAD_ONLY YES)
if(lua_SOURCE_DIR)
    set(GE_LUA_SOURCE_DIR "${lua_SOURCE_DIR}" CACHE INTERNAL "Lua source root")
endif()
