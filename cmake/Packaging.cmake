# Store-ready archive layout. Runtime libraries remain separate from SDK headers.
option(GAMEENGINE_BUNDLE_RUNTIME_DEPS "Bundle non-system runtime dependencies" OFF)
if(GAMEENGINE_BUNDLE_RUNTIME_DEPS)
    if(WIN32)
        # The regex filters must precede the artifact groups (CMake 3.21+).
        install(RUNTIME_DEPENDENCY_SET GameEngineRuntime
            PRE_EXCLUDE_REGEXES "api-ms-.*" "ext-ms-.*"
            POST_EXCLUDE_REGEXES ".*[Ww][Ii][Nn][Dd][Oo][Ww][Ss][/\\\\][Ss][Yy][Ss][Tt][Ee][Mm]32.*"
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
        set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
        include(InstallRequiredSystemLibraries)
        install(PROGRAMS ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS} DESTINATION ${CMAKE_INSTALL_BINDIR})
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Keep libc, display drivers and libstdc++ on the host. OpenSSL, GLFW,
        # FreeType and their non-platform dependencies are resolved recursively.
        install(RUNTIME_DEPENDENCY_SET GameEngineRuntime
            PRE_EXCLUDE_REGEXES "^ld-linux" "^lib(c|m|pthread|dl|rt|stdc\\+\\+|gcc_s)\\.so"
                "^lib(GL|EGL|GLX|OpenGL|GLdispatch|X|xcb|wayland|drm|gbm).*\\.so"
            LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
    else()
        message(FATAL_ERROR "Packages support Linux and Windows only")
    endif()
endif()
file(READ "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md" _ge_notices)
string(REPLACE "(docs/licenses/" "(licenses/" _ge_notices "${_ge_notices}")
file(WRITE "${CMAKE_BINARY_DIR}/THIRD_PARTY_NOTICES.md" "${_ge_notices}")
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${CMAKE_BINARY_DIR}/THIRD_PARTY_NOTICES.md"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/GameEngine)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/docs/licenses/" DESTINATION ${CMAKE_INSTALL_DATADIR}/GameEngine/licenses)
install(FILES "${PROJECT_SOURCE_DIR}/docs/SHIPPING.md" "${PROJECT_SOURCE_DIR}/docs/SDK_POLICY.md"
    "${PROJECT_SOURCE_DIR}/docs/FIRST_GAME.md" "${PROJECT_SOURCE_DIR}/docs/MODDING.md"
    "${PROJECT_SOURCE_DIR}/docs/NETWORKING.md" "${PROJECT_SOURCE_DIR}/docs/ARCHITECTURE.md"
    "${PROJECT_SOURCE_DIR}/docs/INTEGRATION.md"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/GameEngine/docs)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/docs/images/" DESTINATION ${CMAKE_INSTALL_DATADIR}/GameEngine/docs/images)
set(CPACK_PACKAGE_NAME GameEngine)
set(CPACK_PACKAGE_VENDOR GameEngine_CPP)
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "GameEngine SDK and capstone applications")
set(CPACK_PACKAGE_FILE_NAME "GameEngine-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
# Ship stripped binaries; publish the symbols from the unstripped install
# first (scripts/symbol_store.py). Stripping keeps the GNU build ID, so the
# published symbols still match (docs/SHIPPING.md).
set(CPACK_STRIP_FILES TRUE)
set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/LICENSE")
if(WIN32)
    set(CPACK_GENERATOR ZIP)
else()
    set(CPACK_GENERATOR TGZ)
endif()
include(CPack)
