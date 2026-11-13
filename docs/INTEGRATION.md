# Integration

The public CMake target is `GameEngine::engine`, version `0.3.0`.

Both consumption paths below are exercised automatically in CTest and CI.

## 1. `add_subdirectory`

```cmake
set(GAMEENGINE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GAMEENGINE_BUILD_DEMO OFF CACHE BOOL "" FORCE)
add_subdirectory(path/to/GameEngine_CPP ${CMAKE_BINARY_DIR}/engine-build)

target_link_libraries(mygame PRIVATE GameEngine::engine)
```

Pass a distinct binary directory (`engine-build`) when adding from an outer path.

## 2. Installed package (`find_package`)

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
cmake --install build --prefix /path/to/prefix
```

In the downstream project:

```cmake
find_package(GameEngine 0.3 CONFIG REQUIRED)
target_link_libraries(mygame PRIVATE GameEngine::engine)
```

Configure the consumer with `-DCMAKE_PREFIX_PATH=/path/to/prefix`. Third-party
implementations (`glad`, `fastgltf`, `stb`, `MikkTSpace`, `Basis Universal`,
`Dear ImGui`) are compiled as private object libraries directly into
`libengine.a` and never leak into public headers or `GameEngineTargets.cmake`.

## Headless Dedicated-Server Consumers (`D-10`)

```cmake
set(GAMEENGINE_HEADLESS ON CACHE BOOL "" FORCE)
add_subdirectory(path/to/GameEngine_CPP ${CMAKE_BINARY_DIR}/engine-build)
target_link_libraries(myserver PRIVATE GameEngine::engine)
```

Defines `GE_HEADLESS=1` and excludes windowing, `rhi/gl46`, and `render/`,
producing a binary with zero OpenGL or GLFW symbol references while keeping
`core`, `ecs`, `Scene`, `JobSystem`, and `rhi::createMockDevice()` available.

## What is installed

- `bin/gecook` (when `GAMEENGINE_BUILD_TOOLS=ON`)
- `lib/libengine.a`
- `include/{assets,core,ecs,rhi,render,resources}` (including `ecs/ECSManager.inl`; zero OpenGL or third-party vendor header dependencies)
- `lib/cmake/GameEngine/{GameEngineConfig.cmake,GameEngineConfigVersion.cmake,GameEngineTargets.cmake}`
