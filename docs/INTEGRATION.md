# Integration

The public CMake target is `GameEngine::engine`, version `0.4.0` (semantic
versioning and the compatibility rules: [SDK_POLICY.md](SDK_POLICY.md)). The
shortest path from an installed SDK to a running game is
[FIRST_GAME.md](FIRST_GAME.md).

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
find_package(GameEngine 0.4 CONFIG REQUIRED)
target_link_libraries(mygame PRIVATE GameEngine::engine)
```

Configure the consumer with `-DCMAKE_PREFIX_PATH=/path/to/prefix`. The runtime's
third-party code (`glad`, `stb_image_write`, `MikkTSpace`, `meshoptimizer`,
`Dear ImGui`, and the M5 middleware: Jolt, ozz-animation, RmlUi) is compiled as
private object libraries into `libengine.a` and never appears in public headers.
The installed `GameEngineConfig.cmake` finds the system libraries the static
library still links against: OpenSSL 3 (`libcrypto`, for the M6 network
handshake and records), GLFW, glm, and FreeType (RmlUi's font engine). OpenGL
is not linked: GLFW opens the driver at run time and glad loads every GL
function from it, so a program built on the SDK starts on a machine without GL
libraries (the dedicated server needs none).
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

- `bin/gecook`, `bin/m7_capture` and, windowed, `bin/geeditor` (when `GAMEENGINE_BUILD_TOOLS=ON`)
- `bin/{geserver,geclients,gedemo}`, plus `bin/gefps` in a windowed build, and
  `bin/capstone.gepak` when the tools are built to cook it (Capstone A)
- `lib/libengine.a`, and with `GAMEENGINE_BUNDLE_RUNTIME_DEPS=ON` the shared
  libraries it needs from the build host (SHIPPING.md)
- `include/{ai,animation,assets,audio,core,diagnostics,ecs,gameplay,net,physics,render,rhi,scene,scripting,ui,world}`
  (including the generated `core/version.h` and `ecs/ECSManager.inl`; zero
  OpenGL, ENet, OpenSSL, Lua or other third-party vendor header dependencies)
- `share/GameEngine/`: `LICENSE`, `THIRD_PARTY_NOTICES.md`, `licenses/`, `docs/`,
  `examples/first_game/`, `mods/` and, with `GAMEENGINE_BUILD_API_DOCS=ON`,
  the Doxygen API reference in `api/`
- `lib/cmake/GameEngine/{GameEngineConfig.cmake,GameEngineConfigVersion.cmake,GameEngineTargets.cmake}`
