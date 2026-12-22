# 3.30: this consumer builds the engine and its dependencies from source.
cmake_minimum_required(VERSION 3.30)
project(GEConsumer CXX)

# Out-of-tree consumption through add_subdirectory (M1-16).
#
# The engine is built in its own binary subdirectory. Passing `.` here made the
# engine's targets collide with the consumer's binary directory.
set(GAMEENGINE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GAMEENGINE_BUILD_DEMO OFF CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. ${CMAKE_CURRENT_BINARY_DIR}/engine-build)

add_executable(consumer main.cpp consumer.cpp)
target_link_libraries(consumer PRIVATE GameEngine::engine)
