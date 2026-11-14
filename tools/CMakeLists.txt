# Source-format importers are needed by the tools, the tests and the fuzzers.
add_subdirectory(importers)
if(GAMEENGINE_BUILD_TOOLS)
    add_subdirectory(gecook)
    add_subdirectory(geeditor)
endif()
