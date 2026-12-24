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

Configure the consumer with `-DCMAKE_PREFIX_PATH=/path/to/prefix`. The runtime's
third-party code (`glad`, `stb_image_write`, `MikkTSpace`, `meshoptimizer`,
`Dear ImGui`, and the M5 middleware: Jolt, ozz-animation, RmlUi) is compiled as
private object libraries into `libengine.a` and never appears in public headers.
The installed `GameEngineConfig.cmake` finds the system libraries the static
library still links against: OpenSSL 3 (`libcrypto`, for the M6 network
handshake and records), OpenGL, GLFW, glm, and FreeType (RmlUi's font engine).
ENet 1.3.18 (M6 transport) is compiled into `libengine.a` like the other
private third-party code; no ENet header is installed.

Source-format parsers (`fastgltf`, `stb_image`, Basis Universal, zstd, the TGA and
WAV readers) are not in `libengine.a` at all (`D-12`). They live in the tools'
`importers` library. A game loads cooked data produced by `gecook`.

## Headless Dedicated-Server Consumers (`D-10`)

```cmake
set(GAMEENGINE_HEADLESS ON CACHE BOOL "" FORCE)
add_subdirectory(path/to/GameEngine_CPP ${CMAKE_BINARY_DIR}/engine-build)
target_link_libraries(myserver PRIVATE GameEngine::engine)
```

Defines `GE_HEADLESS=1` and excludes windowing, `rhi/gl46`, and `render/`,
producing a binary with zero OpenGL or GLFW symbol references while keeping
`core`, `ecs`, `Scene`, `JobSystem`, `rhi::createMockDevice()`, physics,
gameplay and the whole `net/` layer available. A dedicated server is built this
way: the Capstone A `geserver` links exactly this library (see
[`NETWORKING.md`](NETWORKING.md)). The headless package requires OpenSSL 3 but
not OpenGL or GLFW.

## What is installed

- `bin/gecook` (when `GAMEENGINE_BUILD_TOOLS=ON`)
- `bin/{geserver,geclients,gedemo}`, plus `bin/gefps` in a windowed build, and
  `bin/capstone.gepak` when the tools are built to cook it (Capstone A)
- `lib/libengine.a`
- `include/{assets,core,ecs,gameplay,net,physics,rhi,render,scene}` (including
  `ecs/ECSManager.inl`; zero OpenGL, ENet, OpenSSL or other third-party vendor
  header dependencies)
- `lib/cmake/GameEngine/{GameEngineConfig.cmake,GameEngineConfigVersion.cmake,GameEngineTargets.cmake}`
