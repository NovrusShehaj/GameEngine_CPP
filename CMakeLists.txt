cmake_minimum_required(VERSION 3.15)
project(GameEngine VERSION 0.1.0 LANGUAGES CXX)

# Set C++ standard
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Options
option(BUILD_EDITOR "Build the engine editor" ON)
option(BUILD_DEMO "Build the demo game" ON)

# Include subdirectories
add_subdirectory(engine)
add_subdirectory(games)

# Installation configuration
include(GNUInstallDirs)
