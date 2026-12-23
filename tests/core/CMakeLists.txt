cmake_minimum_required(VERSION 3.25)
project(GameEngineCoreTests LANGUAGES CXX)

# The actual core sources, without graphics or middleware, for fast sanitizer
# and concurrency checks. Also covered by the full engine_tests executable.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(GE_CORE_TSAN "Instrument the core suite with ThreadSanitizer" OFF)
option(GE_CORE_ASAN "Instrument the core suite with ASan and UBSan" OFF)
if(GE_CORE_TSAN AND GE_CORE_ASAN)
    message(FATAL_ERROR "TSan and ASan require separate builds")
endif()
if(GE_CORE_TSAN)
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)
elseif(GE_CORE_ASAN)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()
find_package(Threads REQUIRED)
add_executable(core_tests
    ../test_main.cpp
    ../m2_job_tests.cpp
    ../m2_memory_tests.cpp
    ../m2_ecs_v2_tests.cpp
    ../log_tests.cpp
    ../../engine/src/core/job_system.cpp
    ../../engine/src/diagnostics/thread_signal_stack.cpp # the workers' signal stacks
    ../../engine/src/core/memory.cpp
    ../../engine/src/core/log.cpp
    ../../engine/src/ecs/ecs_manager.cpp
    ../../engine/src/ecs/scheduler.cpp)
target_include_directories(core_tests PRIVATE ../../engine/include ..)
target_link_libraries(core_tests PRIVATE Threads::Threads)
if(MSVC)
    target_compile_options(core_tests PRIVATE /W4 /WX)
else()
    target_compile_options(core_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
enable_testing()
add_test(NAME core_tests COMMAND core_tests)
set_tests_properties(core_tests PROPERTIES TIMEOUT 60)
