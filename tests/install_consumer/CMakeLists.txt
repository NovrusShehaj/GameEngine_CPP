cmake_minimum_required(VERSION 3.25)
project(GEInstallConsumer CXX)

# Consumes an installed GameEngine package exactly as a third party would:
# find_package only, no source tree on the include path (M1-16 gate 4).
find_package(GameEngine 0.2 CONFIG REQUIRED)

add_executable(install_consumer main.cpp)
target_link_libraries(install_consumer PRIVATE GameEngine::engine)
