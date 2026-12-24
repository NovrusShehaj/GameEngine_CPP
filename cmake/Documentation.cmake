# M8-05: the Doxygen API reference for the public headers (opt-in).
option(GAMEENGINE_BUILD_API_DOCS "Build the Doxygen API reference" OFF)
if(GAMEENGINE_BUILD_API_DOCS)
    find_package(Doxygen REQUIRED)
    set(DOXYGEN_PROJECT_NAME "GameEngine SDK")
    set(DOXYGEN_PROJECT_NUMBER "${PROJECT_VERSION}")
    set(DOXYGEN_GENERATE_HTML YES)
    set(DOXYGEN_GENERATE_LATEX NO)
    set(DOXYGEN_HAVE_DOT NO) # graphs multiply the size of every package
    set(DOXYGEN_EXTRACT_ALL YES)
    set(DOXYGEN_RECURSIVE YES)
    set(DOXYGEN_QUIET YES)
    set(DOXYGEN_WARN_LOGFILE "${CMAKE_BINARY_DIR}/api/warnings.log")
    set(DOXYGEN_FULL_PATH_NAMES YES)
    set(DOXYGEN_STRIP_FROM_PATH "${PROJECT_SOURCE_DIR}/engine/include" "${GE_GENERATED_INCLUDE_DIR}")
    set(DOXYGEN_STRIP_FROM_INC_PATH "${PROJECT_SOURCE_DIR}/engine/include" "${GE_GENERATED_INCLUDE_DIR}")
    set(DOXYGEN_EXCLUDE_SYMBOLS "detail" "*::detail::*")
    set(DOXYGEN_USE_MDFILE_AS_MAINPAGE "${PROJECT_SOURCE_DIR}/docs/ARCHITECTURE.md")
    set(DOXYGEN_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/api")
    # Every guide and decision record, so the links between them resolve.
    file(GLOB _ge_doc_pages "${PROJECT_SOURCE_DIR}/docs/*.md" "${PROJECT_SOURCE_DIR}/docs/adr/*.md")
    set(DOXYGEN_IMAGE_PATH "${PROJECT_SOURCE_DIR}/docs/images")
    doxygen_add_docs(api_reference
        "${PROJECT_SOURCE_DIR}/engine/include"
        "${GE_GENERATED_INCLUDE_DIR}"
        ${_ge_doc_pages}
        "${PROJECT_SOURCE_DIR}/docs/plan/engine-production-plan.md"
        ALL
        COMMENT "Building the API reference")
    install(DIRECTORY "${CMAKE_BINARY_DIR}/api/html/"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/GameEngine/api")
endif()
