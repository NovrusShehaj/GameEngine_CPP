cmake_minimum_required(VERSION 3.25)
project(FirstGame LANGUAGES CXX)

# An installed SDK (-DCMAKE_PREFIX_PATH=/path/to/sdk). Inside the engine's own
# build (the tutorial test) the target already exists.
if(NOT TARGET GameEngine::engine)
    find_package(GameEngine 0.4 CONFIG REQUIRED)
endif()

add_executable(first_game main.cpp)
target_link_libraries(first_game PRIVATE GameEngine::engine)
