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
# 4. Windowed UI Middleware (non-headless only)
# ---------------------------------------------------------------------------
if(NOT GAMEENGINE_HEADLESS)
    # 4a. Dear ImGui v1.93.0, docking branch — MIT. The docking tag is the same
    # release plus DockSpace/DockBuilder, which the editor shell needs (M4-05).
    CPMAddPackage(
        NAME imgui
        GITHUB_REPOSITORY ocornut/imgui
        GIT_TAG v1.93.0-docking
        GIT_SHALLOW TRUE
        DOWNLOAD_ONLY YES
    )
    set(GE_IMGUI_INCLUDE_DIR "${imgui_SOURCE_DIR}" CACHE INTERNAL "Dear ImGui headers for tools")
endif()
