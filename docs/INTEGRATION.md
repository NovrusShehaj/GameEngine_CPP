# Integration

The public CMake target is `GameEngine::engine`.

## Using as a subdirectory

```cmake
add_subdirectory(path/to/GameEngine_CPP)
target_link_libraries(mygame PRIVATE GameEngine::engine)
```

No hand-added include paths are needed; the engine exports its public include directories.

## Installed usage

After `cmake --install`, consumers can use:

```cmake
find_package(GameEngine CONFIG REQUIRED)
target_link_libraries(mygame PRIVATE GameEngine::engine)
```

Note: the install/export configuration is implemented in CMake but has not yet been verified in CI on this machine because `cmake` is unavailable in the development environment used to produce this repository.
