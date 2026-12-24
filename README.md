# GameEngine_CPP

A small, single-window, single-threaded C++20/OpenGL game engine in active
development. It is **not production ready**. This README documents what the
repository actually contains, verified by the commands shown.

The roadmap and per-item status live in
[`docs/plan/engine-production-plan.md`](docs/plan/engine-production-plan.md). That
plan is the source of truth for milestone status; this README is the entry
point.

## Current status

- C++20, CMake 3.25+, Ninja.
- Configures, builds, and runs on Linux. The demo opens a real window, obtains
  a 3.3 core OpenGL context, compiles its shaders, and renders.
- 93 CPU tests and 9 real-GL tests pass, including under AddressSanitizer and
  UndefinedBehaviorSanitizer with leak detection.
- A dedicated-server build (`-DGAMEENGINE_HEADLESS=ON`) links with no OpenGL or
  window symbols at all.
- An installed package is consumable by an outside project through
  `find_package(GameEngine)`.
- **Windows and macOS are not verified.** No CI run URL exists yet, so under the
  plan's rules of evidence the milestone is `Code-complete (unverified)`.

## What works

| Area | State |
| --- | --- |
| Window / context | GLFW 3.3+ core context, framebuffer-size events, focus/minimize handling, vsync |
| Main loop | Poll, then fixed-step update, then interpolated render, then swap; bounded catch-up |
| Input | Engine key/mouse enums, pressed/released edges, text input, cursor capture, raw mouse motion |
| Events | Close, resize, framebuffer resize, focus, minimize, key, text, mouse button/move/scroll/raw |
| ECS | Generational entity handles, type-erased component pools, deferred structural edits |
| Scene | ECS-backed transforms, cycle-checked hierarchy, quaternion rotation, cached world matrices |
| Assets | Path-checked loader (traversal rejected), TGA decoding, shared cache with bounded growth |
| Rendering | Shader, texture, vertex/index buffer, VAO, render commands, one forward draw path |
| Diagnostics | Levelled logger with per-line flush; GL error reporting in debug builds |
| Tooling | Fuzz targets for the TGA and shader-source readers; clang-format and clang-tidy gates |

## What does not exist

Physics, audio, networking, scripting, animation, an editor, asset cooking,
serialized scenes, multiple render backends, and advanced rendering (deferred
shading, shadows, post-processing, PBR). The previous stubs for those were
deleted rather than kept as non-compiling placeholders; git history preserves
them.

## Build

Prerequisites (Linux):

```bash
# Arch
sudo pacman -S --needed cmake ninja gcc clang glfw glm
# Debian/Ubuntu
sudo apt install cmake ninja-build g++ clang libglfw3-dev libglm-dev libgl1-mesa-dev
```

Then:

```bash
cmake --preset dev-debug
cmake --build --preset dev-debug
ctest --preset dev-debug
```

Presets: `dev-debug`, `dev-release`, `asan-ubsan`, and `ci-*` variants. All
enable `-Werror` and tests.

Equivalent without presets:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
      -DGAMEENGINE_BUILD_TESTS=ON -DGAMEENGINE_WARNINGS_AS_ERRORS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Run the demo:

```bash
./build/games/demo/demo
```

## Options

| Option | Default | Meaning |
| --- | --- | --- |
| `GAMEENGINE_BUILD_TESTS` | ON | Build the CPU and GL test suites |
| `GAMEENGINE_BUILD_DEMO` | ON | Build the demo; forced off in headless builds |
| `GAMEENGINE_HEADLESS` | OFF | Dedicated-server build: no window, GL, or GLFW (D-10) |
| `GAMEENGINE_WARNINGS_AS_ERRORS` | OFF | Treat project warnings as errors |
| `GAMEENGINE_ENABLE_SANITIZERS` | OFF | AddressSanitizer + UndefinedBehaviorSanitizer |
| `GAMEENGINE_BUILD_FUZZERS` | OFF | libFuzzer targets (Clang only) |
| `GAMEENGINE_ENABLE_EDITOR` | OFF | Rejected with a diagnostic: the editor is not implemented |

## Tests

Two labels:

```bash
ctest --test-dir build -L cpu   # no display needed
ctest --test-dir build -L gl    # needs a GL context
```

The `gl` suite renders offscreen into a framebuffer object and reads pixels
back, so it needs a driver but not a visible window. On a headless machine:

```bash
xvfb-run --auto-servernum ctest --test-dir build -L gl
```

If no display is reachable, the GL suite exits with code 77, which CTest records
as SKIPPED rather than a pass.

## Assets

Assets are resolved against an explicit root, never the working directory. By
default that is `<directory-of-executable>/assets`. Override it with
`GAMEENGINE_ASSET_ROOT`. Paths that are absolute or escape the root (including
through a symlink) are rejected before any file is opened. The demo's assets are
copied next to its executable during the build.

## Repository layout

```
engine/include/{core,ecs,graphics,resources}   public headers (installed)
engine/src/{core,ecs,graphics,resources}       implementation
games/demo                                     demo executable
tests/                                         CPU and GL test suites
tests/install_consumer                         find_package consumer
fuzz/                                          libFuzzer targets and corpora
cmake/                                         warning, sanitizer, package config
assets/                                        demo assets
```

Layering: `core` depends on neither GLFW nor OpenGL, which is what makes the
headless build possible. Only `graphics/` and the platform layer
(`window.cpp`, `application`) touch GL and GLFW.

## Platform support

| Platform | Status |
| --- | --- |
| Linux (GCC, Clang) | Primary; Debug and Release build and all tests pass |
| Linux headless | Builds and passes; zero GL/GLFW symbols |
| Windows (MSVC) | Unverified |
| macOS | Unverified |

## License

MIT. See `LICENSE`.
