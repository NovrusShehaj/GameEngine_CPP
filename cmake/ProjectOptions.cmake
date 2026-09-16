# Project-wide warning options (PR-26).
#
# Usage: include(cmake/ProjectOptions.cmake) then call
# gameengine_apply_project_warnings(). The flags are attached to an INTERFACE
# target, so they apply to project targets only and are never exported to
# downstream consumers.
include_guard(GLOBAL)

function(gameengine_apply_project_warnings)
    add_library(gameengine_project_warnings INTERFACE)
    if(MSVC)
        target_compile_options(gameengine_project_warnings INTERFACE
            /W4 /permissive-)
    else()
        target_compile_options(gameengine_project_warnings INTERFACE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
    endif()
    if(GAMEENGINE_WARNINGS_AS_ERRORS)
        if(MSVC)
            target_compile_options(gameengine_project_warnings INTERFACE /WX)
        else()
            target_compile_options(gameengine_project_warnings INTERFACE -Werror)
        endif()
    endif()
endfunction()
