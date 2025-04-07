file(GLOB_RECURSE DEMO_SOURCES *.cpp)
file(GLOB_RECURSE DEMO_HEADERS *.h)

add_executable(demo ${DEMO_SOURCES} ${DEMO_HEADERS})
target_link_libraries(demo PRIVATE engine)
