# GameEngine_CPP

A small, single-window, single-threaded C++17/OpenGL game engine in early
development. It is **not production ready yet**. This README documents what the
repository actually contains today; see
`.cursor/production-readiness-plan.md` for the audited gap list and roadmap.

## Current status

- Working CPU core that passes an independent 39-case test suite:
  fixed-step frame clock with bounded catch-up, application/GLFW lifecycle,
  an Entity Component System with generational entity handles, scenes with
  transform hierarchies and cycle rejection, and a logger.
- A forward-rendering foundation with a self-contained OpenGL 3.3 loader
  (`gl_loader`), RAII shader/texture/vertex-buffer/vertex-array wrappers and a
  render-command facade, plus a demo game entry point.
- **Build status: UNVERIFIED in CI.** This repository has not yet been compiled
  with cmake in the author environment (`cmake` unavailable there); engine
  sources and the full test suite were validated with direct `g++ -std=c++17`
  compile and link. CMake glue exists but real end-to-end builds on Windows and
  macOS are not yet verified. Linux with GLFW + glm is the primary target.
- Unsupported experimental code (deferred renderer, SSR, PBR material,
  post-processing, shadow maps) is intentionally excluded from the default
  build; it is not implemented.

## Build requirements

- CMake 3.16+
- A C++17 compiler (GCC / Clang / MSVC)
- GLFW 3.3+, GLM (system packages are auto-discovered; clear error if missing)

## Build (once `cmake` and dependencies are available)

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DGAMEENGINE_BUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Enable the demo (default on): `-DGAMEENGINE_BUILD_DEMO=ON`.
The editor target is intentionally rejected: it is not implemented.

## Repository layout

- `engine/` — the static engine library (`GameEngine::engine`)
  - `core/` — application, window, input, events, frame clock, scene, transform, camera, logging
  - `ecs/` — Entity/Component/System/ECSManager
  - `graphics/` — GL loader, shader, texture, buffers, render command, renderer
  - `resources/` — asset manager
- `games/demo/` — the demo executable
- `tests/` — CPU test suite plus a mock GL backend
- `.cursor/production-readiness-plan.md` — audited plan and gap analysis

## Platform support

| Platform | Status |
|----------|--------|
| Linux    | Intended primary; compile-level validation done, full build unverified |
| Windows  | Intended; unverified |
| macOS    | Unverified (context/profile requirements not yet validated) |

## License

This project is licensed under the MIT License. See `LICENSE` for the full text.
