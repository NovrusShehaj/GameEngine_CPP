# tests/run_geeditor_script.cmake (M4-05)
# Copies the editor fixture project to a scratch directory, runs geeditor on
# an automation script there, and checks the result.
#   -DGEEDITOR=<exe> -DFIXTURE=<dir> -DWORK=<dir> -DSCRIPT=<file> [-DHEADLESS=ON]
foreach(var GEEDITOR FIXTURE WORK SCRIPT)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "run_geeditor_script: ${var} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")
file(COPY "${FIXTURE}/" DESTINATION "${WORK}" PATTERN "*.gescript" EXCLUDE)

set(args --project "${WORK}" --script "${SCRIPT}")
if(HEADLESS)
    list(APPEND args --headless)
endif()
execute_process(COMMAND "${GEEDITOR}" ${args}
                RESULT_VARIABLE result
                OUTPUT_VARIABLE out
                ERROR_VARIABLE err
                TIMEOUT 240)
message("${out}")
if(err)
    message("${err}")
endif()
if(NOT result EQUAL 0)
    message(FATAL_ERROR "geeditor exited with '${result}'")
endif()
# The windowed editor renders every frame, so every placed asset must load from
# the cook cache the editor itself produced.
if("${out}${err}" MATCHES "SceneAssetBinder: [^\n]* failed")
    message(FATAL_ERROR "the editor viewport could not load an asset it placed")
endif()
foreach(f levels/arena.level levels/arena_resaved.level prefabs/crate.prefab)
    if(NOT EXISTS "${WORK}/${f}")
        message(FATAL_ERROR "geeditor did not write ${f}")
    endif()
endforeach()
file(SHA256 "${WORK}/levels/arena.level" a)
file(SHA256 "${WORK}/levels/arena_resaved.level" b)
if(NOT a STREQUAL b)
    message(FATAL_ERROR "re-saved level differs from the saved level")
endif()
message("geeditor script OK; arena.level sha256 ${a}")
