# M2-10: the benchmark suite. `ge_bench --json FILE` writes a report that
# scripts/check_benchmarks.py compares against another one.
add_executable(ge_bench main.cpp)
target_link_libraries(ge_bench PRIVATE GameEngine::engine)
gameengine_set_warnings(ge_bench)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # ge_bench replaces operator new/delete with malloc/free to count
    # allocations; GCC's inliner then reports the pairing as mismatched.
    target_compile_options(ge_bench PRIVATE -Wno-mismatched-new-delete)
endif()

if(GAMEENGINE_BUILD_TESTS)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    add_test(NAME m2_benchmark_report_gate
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/m2_benchmark_test.py")
    set_tests_properties(m2_benchmark_report_gate PROPERTIES LABELS "cpu" TIMEOUT 30)
    # The allocation gate is deterministic, so every build checks it. Timing
    # gates need a quiet Release build: run `ge_bench --gates` by hand or in
    # the benchmark CI job.
    add_test(NAME m2_ecs_allocation_gate COMMAND ge_bench --quick --repeat 2 --gates)
    set_tests_properties(m2_ecs_allocation_gate PROPERTIES LABELS "cpu" TIMEOUT 300)
endif()
