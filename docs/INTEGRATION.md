# Integration

The public CMake target is `GameEngine::engine`, version 0.2.0.

Two supported consumption paths. Both are exercised in CI, so neither is
aspirational.

## 1. `add_subdirectory`

```cmake
set(GAMEENGINE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GAMEENGINE_BUILD_DEMO OFF CACHE BOOL "" FORCE)
add_subdirectory(path/to/GameEngine_CPP ${CMAKE_BINARY_DIR}/engine-build)

target_link_libraries(mygame PRIVATE GameEngine::engine)
```

Pass a distinct binary directory. Using `.` makes the engine's targets collide
with the consumer's own binary directory.

No include paths need to be added: the target exports its public headers.

## 2. Installed package

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
cmake --install build --prefix /path/to/prefix
```

Then, in the consumer:

```cmake
find_package(GameEngine 0.2 CONFIG REQUIRED)
target_link_libraries(mygame PRIVATE GameEngine::engine)
```

Configure with `-DCMAKE_PREFIX_PATH=/path/to/prefix`. The package config calls
`find_dependency` for OpenGL, GLFW and GLM, so those must be discoverable too.

## Headless consumers

A dedicated server does not need a window or a GPU:

```cmake
set(GAMEENGINE_HEADLESS ON CACHE BOOL "" FORCE)
add_subdirectory(path/to/GameEngine_CPP ${CMAKE_BINARY_DIR}/engine-build)
target_link_libraries(myserver PRIVATE GameEngine::engine)
```

The target then defines `GE_HEADLESS=1` and excludes the window, application and
graphics sources. Core, ECS, scene and resources remain available. Game code that
must build in both modes should gate window and rendering code on `GE_HEADLESS`.

## What is installed

- `libengine.a`
- headers under `include/{core,ecs,graphics,resources}` (including
  `ecs/ECSManager.inl`, which the public ECS header requires)
- `lib/cmake/GameEngine/GameEngineConfig.cmake`, the version file, and the
  exported targets

Unsupported experimental headers are not installed. If you were relying on
`deferred_renderer.h`, `ssr.h`, `shadow_map.h`, `post_processor.h` or
`pbr_material.h`, those files were deleted in M2-01: they never compiled, and git
history preserves them.
