# Engine library
file(GLOB_RECURSE ENGINE_SOURCES src/*.cpp)
file(GLOB_RECURSE ENGINE_HEADERS include/*.h)

add_library(engine STATIC ${ENGINE_SOURCES} ${ENGINE_HEADERS})
target_include_directories(engine PUBLIC include)

# Find dependencies
find_package(OpenGL REQUIRED)
find_package(GLFW3 REQUIRED)
find_package(glm REQUIRED)

target_link_libraries(engine PUBLIC OpenGL::GL GLFW glm)

# If building editor
if(BUILD_EDITOR)
    add_executable(engine-editor editor/main.cpp)
    target_link_libraries(engine-editor PRIVATE engine)
endif()
