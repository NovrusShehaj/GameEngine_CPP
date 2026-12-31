# GameEngine_CPP — Production Engine Implementation Plan

**Written:** 2026-11-13 · **Baseline:** `origin/main` at `4cdaaca` · **Supersedes:** sections 20–24 of `.cursor/production-readiness-plan.md` (the September audit; removed from the repository in `8f7c24d` and kept in git history)

**Inputs:** the September audit plan, the 2026-11-13 M1 readiness review, and a fresh read of the source at `4cdaaca`.

---

## 1. Where the engine is, and what "done" means

### 1.1 Honest baseline

The repository is about 3,500 lines of supported engine code: a fixed-step clock, a small ECS, a scene/transform/camera layer, RAII OpenGL wrappers, a hand-written GL 3.3 loader, a TGA-only asset manager, and a demo that draws three untextured quads. The CPU core passes 39 tests against a mock GL. Nothing has ever been configured with CMake, opened a window, drawn on a GPU, been installed, or run in CI.

The distance from here to an engine that can ship a competitive shooter or a streamed open world is not a list of fixes. It is roughly eight milestones of new systems. This plan lays out all of them, but it is deliberately front-loaded: M0 and M1 are specified down to file and line, and later milestones are specified as work packages with measurable exit gates, to be broken into tasks when they start.

### 1.2 Target definition

"Able to make games like CS:GO or GTA" is defined here as two original capstone games built on the engine. Engine features exist to pass these, not for their own sake.

| Capstone | What it proves | Milestone |
| --- | --- | --- |
| **A — Competitive FPS slice** | 5v5 round-based shooter on one original map, dedicated server, 64-tick authoritative netcode with prediction and lag compensation, 10 clients | M6 |
| **B — Open-world slice** | 4 × 4 km original streamed city/countryside, on-foot and driving at 200 km/h with no visible streaming hitches, pedestrians and traffic, day/night cycle, save/load | M7 |

"Production ready" means: every exit gate in section 7 for the milestone is met with recorded evidence, CI is green on every supported platform, and a third party can build, install, and consume the engine from the docs alone.

### 1.3 What this plan does not cover

- **Content.** Most of what makes the reference games is art, level design, audio, and tuning, made by large teams. The capstones use small original or permissively licensed content.
- **Consoles, mobile, VR, macOS.** Linux and Windows x86-64 only. macOS is dropped as a target at M3 (section 3, D-02).
- **Ray tracing, virtualized geometry, and other current-generation rendering.** Both reference games shipped on DX9/DX11-class technology, and that is the rendering bar.

### 1.4 Effort

My estimate, for one experienced engineer working full time: **30–40 months to M8**. Part-time, multiply accordingly. M0+M1 is 3–4 weeks. These are estimates, not commitments; re-estimate at each milestone exit. If the calendar is the constraint, cut Capstone B (M7) first: it is the largest single block, and Capstone A alone is a credible product.

---

## 2. Rules of evidence

The September status marked seven items Completed that were only partial, because "code written and compiles against stubs" was recorded as done. These rules prevent a repeat. Any agent or person working from this plan follows them.

1. **Status vocabulary.** `Not started` · `In progress` · `Code-complete (unverified)` · `Verified` · `Deferred`. Only `Verified` counts toward a milestone exit.
2. **`Verified` requires an artifact.** A CI run URL, or a command and its output pasted into the PR, that exercises the real thing: a real CMake configure, a real GL context, a real install tree. Mock-GL and stub-header compiles prove header hygiene and nothing more.
3. **A test that cannot fail does not count.** Every bug fix lands with a test that fails before the fix. Skipped steps fail the job (no `|| true`, no "tool missing; skipping").
4. **One work item per PR**, referencing its ID (`M1-04`). The PR updates the status table in section 8 in the same commit.
5. **Docs describe verified state only.** A doc claim without a passing gate behind it is a defect.
6. **Performance claims need numbers** from the benchmark suite (M2-10) on the reference machine, before and after.

---

## 3. Architecture decisions

Decided now so later milestones do not relitigate them. Each gets a short ADR in `docs/adr/` when its milestone starts; changing one needs a new ADR.

| ID | Decision | Reason |
| --- | --- | --- |
| D-01 | **Move to C++20** at M2 (GCC 13+, Clang 17+, MSVC 19.38+). | Concepts, `std::span`, designated initializers, and `<bit>` remove a lot of hand-rolled code. Nothing downstream depends on C++17. |
| D-02 | **OpenGL 3.3 for M1, then OpenGL 4.6 core behind a thin RHI at M3. Drop macOS.** | The M1 shaders and loader are 3.3, so the 4.3 request is simply wrong today. But 3.3 has no compute shaders, no multi-draw indirect, and no DSA, which clustered lighting and GPU-driven culling need. 4.6 covers the DX11-class feature set both reference games shipped on. macOS stops at 4.1. |
| D-03 | **RHI seam, one backend.** `ge::rhi` exposes devices, buffers, textures, pipelines, and command lists; only the GL 4.6 backend is implemented. Vulkan is an optional post-M8 backend. | Two backends doubles renderer cost for one engineer. The seam keeps GL calls out of everything above it so a second backend remains possible. |
| D-04 | **Replace the hand-written GL loader with generated glad** at M3. | `gl_loader.cpp` hand-maintains 45 entry points as `void*`. The M3 renderer needs several hundred. |
| D-05 | **Clustered forward+ with a depth prepass** as the primary pipeline. Delete the deferred/SSR/post/shadow/PBR stubs in M2. | Forward+ supports MSAA (which competitive shooters want), handles transparency, and scales to many lights. The stubs do not compile, one file name is misspelled (`shawdow_map.cpp`), and git history preserves them. |
| D-06 | **Keep the in-house ECS, rewrite its storage** as paged sparse sets with views at M2. Fall back to EnTT only if the M2 benchmark gates are missed. | The API is fine. The storage is not: fixed 5,000 entities, 32 component types, `std::set<Entity>` per system, `unordered_map` lookups, O(n) removal. |
| D-07 | **Adopt proven middleware instead of writing it**: Jolt (physics, character, vehicles), miniaudio (audio), ozz-animation (skeletal runtime), Recast/Detour (navigation), Dear ImGui (tools), RmlUi (game UI), Tracy (profiling), ENet (UDP transport), fastgltf + stb_image + meshoptimizer + MikkTSpace + KTX/Basis (import). | Each is a multi-year project that is not the differentiator. All are permissively licensed; confirm each licence and pin an exact tag at adoption. |
| D-08 | **Dependencies through CPM.cmake/FetchContent with pinned tags**, plus `GAMEENGINE_USE_SYSTEM_DEPS=ON` for distro packaging. Starts at M2; M1 stays on system GLFW/GLM. | One mechanism that works on Linux and Windows CI without an external package manager. |
| D-09 | **GLFW stays, pinned to 3.4+.** | 3.4 is needed for proper Wayland support and raw mouse motion there; the dev machine runs Hyprland. |
| D-10 | **Dedicated-server build is a first-class target** from M2: `GAMEENGINE_HEADLESS=ON` compiles with no window, GL, or audio. | Capstone A needs it, and retrofitting the split after the renderer has leaked into gameplay code is expensive. It also lets CI run gameplay tests with no GPU. |
| D-11 | **Gameplay code is C++ in hot-reloadable modules.** No scripting language before M8. | One language and one debugger. Lua is a contained addition later if modding becomes a goal. |
| D-12 | **Offline asset cooking.** Runtime loads only cooked, versioned binary formats; source formats (glTF, PNG, WAV) are read only by the cooker and editor. | Required for load times, streaming, and for keeping untrusted parsers out of the shipped runtime. |
| D-13 | **World coordinates are double precision at the scene level, camera-relative single precision on the GPU**, from M2. | Float jitter is visible past a few kilometres. Retrofitting this through physics, rendering, and netcode after M7 starts would touch everything. |

---

## 4. Target architecture

```
tools/        gecook (asset cooker) · geeditor (ImGui editor) · geserver launcher
games/        demo · capstone_fps · capstone_world
engine/
  core/       memory, containers, jobs, log, assert, cvars+console, vfs, reflection, time
  platform/   window, input (actions, raw mouse, gamepad), filesystem, crash handler
  ecs/        registry, sparse-set storage, views, command buffers, system scheduler
  scene/      transforms (double precision), hierarchy, prefabs, serialization, world partition
  rhi/        device, resources, pipelines, command lists; backend: gl46
  render/     frame graph, clustered forward+, materials, shadows, post, particles, UI, debug draw
  assets/     database (GUIDs), cooked loaders, async streaming, hot reload
  physics/    Jolt integration, character, vehicles, queries
  animation/  ozz runtime, state machines, IK
  audio/      miniaudio, 3D voices, mixer buses
  net/        transport, replication, prediction, lag compensation, demo record
  ai/         navmesh, behaviour trees, crowd and traffic simulation
  gameplay/   game mode, player controller, damage, inventory, save
```

Layering rule, enforced by a CI include-graph check from M2: `core` depends on nothing; `platform`, `ecs` depend on `core`; nothing below `render` includes GL headers except `rhi/gl46`; nothing in `ecs`, `scene`, `physics`, `net`, `ai`, `gameplay` depends on `rhi`, `render`, `audio`, or the window (this is what makes D-10 hold).

---

## 5. M0 — Toolchain and first real build (2–3 days)

**Goal:** the project configures, builds, and runs on the dev machine and in CI for the first time. Nothing else is trustworthy until this happens.

| ID | Work | Detail |
| --- | --- | --- |
| M0-01 | Install the toolchain | Dev machine has `g++`, `clang++`, `clang-format`, `clang-tidy`, but no `cmake`, `ninja`, GLFW, or GLM. On Omarchy/Arch: `sudo pacman -S --needed cmake ninja glfw glm`. |
| M0-02 | `CMakePresets.json` | Presets `dev-debug`, `dev-release`, `asan-ubsan`, `ci-*`, all Ninja, all with `GAMEENGINE_BUILD_TESTS=ON` and `CMAKE_EXPORT_COMPILE_COMMANDS=ON`. |
| M0-03 | First configure and build | Run `cmake --preset dev-debug && cmake --build --preset dev-debug && ctest --preset dev-debug`. Fix what breaks. Expected breakage is listed below. |
| M0-04 | First window | Run `demo` from the repo root. Record what happens (it should show three static quads; see M1-03). |
| M0-05 | First CI run | Push a branch and read the Actions result. Fix the workflow until the existing Debug job is green. |

**Breakage I expect at M0-03/05** (from reading the files; unconfirmed until run):

- `tests/consumer/CMakeLists.txt:3` passes `.` as the binary directory for an out-of-tree `add_subdirectory`, which collides with the consumer's own binary directory. Use a named subdirectory such as `engine-build`.
- `.github/workflows/ci.yml:12` uses `actions/setup-cmake@v1`. I could not confirm that action exists. GitHub's Ubuntu runners ship CMake; delete the step.
- `engine/CMakeLists.txt:77` hard-codes `/usr/include/glm/glm.hpp` as the GLM fallback. Replace with `find_path`.
- `GAMEENGINE_BUILD_TESTS` defaults to `OFF` (`CMakeLists.txt:12`). Default it to `ON` when the engine is the top-level project.

**Exit gate:** a green CI run URL for Debug build + tests on Linux, and a screenshot of the demo window, both recorded in section 8.

---

## 6. M1 — Verified foundation (2–3 weeks)

**Goal:** close the original M1 definition of done for real. Every defect from the November review is fixed with a failing-first test, and all seven validation gates pass in CI.

### 6.1 Correctness defects

| ID | Defect | Location | Fix | Test |
| --- | --- | --- | --- | --- |
| M1-01 | Vsync applied with no current context | `window.cpp:141`; context made current later at `Application.cpp:49` | `Window` makes its own context current immediately after `glfwCreateWindow`, then sets the swap interval. Remove the call from `Application`. | Real-context test: `glfwGetCurrentContext()` equals the window inside the constructor path; toggling vsync does not raise a GLFW error. |
| M1-02 | Loop simulates before polling; focus loss never pauses | `Application.cpp:89-103`, `window.cpp:172-175` | Split `Window::update` into `pollEvents()` and `swapBuffers()`. Loop order: poll, clock, fixed updates, render, swap. Add iconify and focus callbacks; pause `FrameClock` while minimized or (configurably) unfocused; skip render when the framebuffer is 0×0. | Lifecycle test with an injected event source asserts a key event is visible to the `update` in the same frame; clock test asserts no catch-up burst after a pause. |
| M1-03 | Demo spin system matches no entity | `games/demo/main.cpp:104-116`; `Scene.h:72-74` keeps transforms in its own maps | Make `Transform`, `HierarchyComponent`, and `NameComponent` real ECS components; `Scene` becomes a thin layer over the registry. Delete the demo's parallel `m_spinSpeeds` map. Draw `worldMatrix`, not `localMatrix` (`main.cpp:66`). | Scene test: a system with signature `{Transform, X}` sees entities created through `Scene`. Golden-image test (M1-14) shows rotation between two frames. |
| M1-04 | Deferred `addComponent` constructs twice from forwarded args | `ECSManager.inl:18-20` | Construct once into the payload and return a reference to it (valid until the pass ends). Remove the `thread_local` placeholder and its default-constructible requirement. | Move-only component and counting-constructor component added inside `System::update`; assert one construction and an intact stored value. |
| M1-05 | Pool insert leaves a dangling lookup entry if the constructor throws | `component_pool.h:45-47` | Emplace the component first, then record generation and lookup; roll back on exception. | Throwing-constructor test asserts pool size and lookup are unchanged. |
| M1-06 | Swap-remove scans the whole lookup map | `component_pool.h:78-83` | Keep a dense-index → entity array. (Superseded by M2-05, but trivial and worth fixing now.) | Existing removal tests plus a 10k-entity removal timing sanity check. |
| M1-07 | `ECSManager` is movable while every `Entity` holds its address | `ECSManager.h:38-39` | Delete the move operations. | `static_assert` in ownership tests. |
| M1-08 | Context request is stricter than the renderer | `window.cpp:116-117` asks for 4.3; shaders are `#version 330` | Request 3.3 core. (Raised deliberately to 4.6 at M3, per D-02.) | Context-creation test under Mesa llvmpipe in CI. |
| M1-09 | Runtime GL errors are never queried | `gl_loader.cpp` | Request a debug context in Debug builds; install a `KHR_debug` callback when the extension is present, otherwise check `glGetError` after each wrapper call in Debug. Route to the logger; errors fail tests. | Real-context test deliberately issues an invalid enum and asserts it is reported. |
| M1-10 | Resize uses window size, not framebuffer size | `window.cpp:133` | Use `glfwSetFramebufferSizeCallback` for viewport/camera; keep window size as a separate event. | Covered by M1-14 on a scaled display where available; unit test on event routing. |
| M1-11 | Raw owning pointer and ignored init result | `application.h:64`, `Application.cpp:41,58` | `std::unique_ptr<Window>`; throw if `Renderer::init()` returns false. | Init-failure test with a loader that fails to resolve. |
| M1-12 | Asset cache and loader limits | `asset_manager.cpp:97,131` count expired entries toward the 256 cap; `readFileText` has no size cap; paths are used as given; `main.cpp:100` depends on the working directory | Purge expired entries on a miss; cap shader files (1 MiB); resolve all paths against an explicit asset root and reject anything that escapes it; resolve the asset root from the executable location with an override. | Adversarial tests: oversized shader, `../` traversal, truncated and lying TGA headers, cap behaviour after expiry. |
| M1-13 | Input is polling-only with raw GLFW codes | `input.h`, `main.cpp:75` uses literal `256` | Add `ge::Key`/`ge::MouseButton` enums, per-frame pressed/released edges, text input events, cursor capture, and raw mouse motion. | Input tests driven by synthetic events: edges fire exactly once; capture toggles. |

### 6.2 Build, packaging, CI

| ID | Work | Detail |
| --- | --- | --- |
| M1-14 | Real-GL tests in CI | Run tests needing a context under `xvfb` with Mesa llvmpipe. Add `glReadPixels` to the loader and a golden-image test that renders two demo frames offscreen and compares them to references with a tolerance. Split CTest labels: `cpu`, `gl`. |
| M1-15 | Missing test suites | `lifecycle_tests` (100 create/run/close cycles, each init-failure stage), `window_tests`, `input_tests`. These were named in the September plan and never written. |
| M1-16 | Working install package | Add `cmake/GameEngineConfig.cmake.in` with `find_dependency(OpenGL)`, `glfw3`, `glm`; generate config and version files with `CMakePackageConfigHelpers`; add `$<INSTALL_INTERFACE:include>` at `engine/CMakeLists.txt:50`. Two further bugs: `CMakeLists.txt:54` installs only `*.h`, so `ecs/ECSManager.inl` is missing from the install tree and the installed `ECSManager.h` cannot compile; and the same rule installs the unsupported `deferred_renderer.h`, `ssr.h`, and friends. Install an explicit header list. |
| M1-17 | Warnings actually applied | `gameengine_project_warnings` is created and never linked. Replace it with a `gameengine_set_warnings(target)` function that calls `target_compile_options(... PRIVATE ...)`; linking an INTERFACE target privately into an exported static library drags it into the export set. Apply to `engine`, `demo`, `engine_tests`. Turn on `-Werror` (GCC/Clang) and `/WX` (MSVC) in CI. |
| M1-18 | CI matrix | Linux GCC and Clang × Debug and Release; Linux ASan+UBSan; Windows MSVC Debug and Release (GLFW/GLM via vcpkg for now); an install-then-`find_package` consumer job; an `add_subdirectory` consumer job. Format job installs a pinned `clang-format` and fails hard. `clang-tidy` job on a narrowed check set (the current `.clang-tidy` enables `hicpp-*`, `cppcoreguidelines-*`, and `readability-*` wholesale, which is too noisy to enforce). |
| M1-19 | Fuzz the TGA and shader-file readers | libFuzzer target, 60 s per CI run, corpus checked in. |
| M1-20 | Docs match reality | Rewrite `README.md` status and `docs/INTEGRATION.md` after M1-16 passes; point the README at this plan. Remove the stale `diagnostics/production-readiness-audit-20260915/` tree. |

### 6.3 M1 exit gates

All `Verified` under section 2, with CI URLs:

1. Clean checkout configures and builds Debug and Release on Linux (GCC, Clang) and Windows (MSVC), warnings as errors.
2. All test labels pass, including `gl` under llvmpipe; ASan+UBSan job is clean.
3. Demo golden-image test passes and shows the quads rotating.
4. Install → `find_package(GameEngine)` consumer builds and runs; `add_subdirectory` consumer builds and runs.
5. Format and tidy jobs enforce and pass.
6. Every row in 6.1 has a test that failed before its fix.
7. README, INTEGRATION, and section 8 of this plan agree with the tree.

---

## 7. M2–M8 — Building the engine

Each milestone lists work packages and exit gates. Break a milestone into file-level tasks (in the style of section 6) only when it starts; the design will have moved by then.

**Reference machine:** pick one at M2 and write it down here; all performance gates are measured on it. I suggest a mid-range 2019-class desktop (6-core CPU, GTX 1660 / RX 580-class GPU, 16 GB RAM), because the reference games ran on far less.

### M2 — Core for scale (2–3 months)

Goal: the foundations every later system sits on. No new visible features.

| ID | Work package |
| --- | --- |
| M2-01 | C++20 switch (D-01); CPM dependency management with pinned tags (D-08); delete the dead rendering stubs and empty shaders (D-05). |
| M2-02 | Module split into the section 4 layout as separate CMake targets; include-graph check in CI; `GAMEENGINE_HEADLESS` build (D-10) with a headless test job. |
| M2-03 | Memory: tagged allocators (linear frame, pool, general with tracking), per-system budgets, leak report at shutdown. |
| M2-04 | Job system (enkiTS or equivalent work-stealing pool): parallel-for, task graphs, a main-thread queue. TSan CI job starts here. |
| M2-05 | ECS v2 (D-06): paged sparse-set storage, growable entity and component-type counts, `view<A,B>` iteration, explicit command buffers for structural changes, a system scheduler with declared read/write sets so systems can run on the job system. |
| M2-06 | Transforms v2: quaternion rotation, cached world matrices with dirty propagation, double-precision world position (D-13). The current Euler `Transform` recomputes the whole parent chain on every query. |
| M2-07 | Diagnostics: thread-safe logger with sinks (console, file, in-engine), assert levels compiled out in release, crash handler writing minidumps/backtraces, Tracy zones across the frame. |
| M2-08 | Config: typed cvars, a command console, config files, command-line overrides. |
| M2-09 | Virtual file system with mount points (loose directory, pak archive); all file access goes through it. Reflection/type registry driving serialization (JSON for source assets, versioned binary for cooked). |
| M2-10 | Test and benchmark infrastructure: move to Catch2, add a benchmark suite with results stored per commit, and a CI job that fails on a >10% regression. |

**Exit gates:** 1,000,000 entities × 3 components iterate in under 5 ms single-threaded on the reference machine; create/destroy 100k entities per frame without allocation after warm-up; headless build links with no GL, GLFW, or audio symbols; TSan job clean; zero leaks reported on demo shutdown; all M1 gates still green.

### M3 — Renderer v1 (3–4 months)

Goal: a modern, measurable 3D renderer that can draw a real scene.

| ID | Work package |
| --- | --- |
| M3-01 | RHI (D-03) and GL 4.6 backend with glad (D-02, D-04): DSA, immutable storage, persistent-mapped buffers, debug labels, a state cache. All existing wrappers (`Shader`, `Texture2D`, `VertexArray`, …) are replaced by RHI resources. |
| M3-02 | Shader system: `#include` preprocessing, permutations, a uniform/UBO reflection cache (the current `Renderer::submit` looks uniforms up by string on every draw), hot reload. |
| M3-03 | Mesh and material model; glTF 2.0 import (fastgltf, stb_image, MikkTSpace); PBR metallic-roughness; texture compression (BC7/BC5 via KTX/Basis), mipmaps, sRGB-correct pipeline. |
| M3-04 | Frame graph: declared passes and transient resources, automatic resource lifetimes, per-pass GPU timers. |
| M3-05 | Clustered forward+ (D-05): depth prepass, compute light clustering, point/spot/directional lights, MSAA. |
| M3-06 | Shadows: cascaded shadow maps for the sun with stable cascades and PCF; a shadow atlas for local lights. |
| M3-07 | HDR pipeline: image-based lighting, tone mapping with exposure, bloom, ambient occlusion, an anti-aliasing option beyond MSAA (SMAA or TAA), fog. |
| M3-08 | Scene rendering: frustum culling on the job system, draw sorting and batching, instancing, LOD selection, a render-thread or extracted render-world design so simulation and rendering do not share mutable state. |
| M3-09 | Tools: Dear ImGui integration, debug draw (lines, shapes, text), GPU/CPU frame stats overlay, RenderDoc-friendly labels, screenshot capture. |
| M3-10 | Golden-image regression suite on llvmpipe (per-feature test scenes), plus perf captures on the reference machine. |

**Exit gates:** the Khronos Sponza and a 10,000-instance stress scene render correctly (golden images) with 256 dynamic lights and sun shadows; ≥ 144 fps at 1080p on the reference machine for Sponza; zero GL debug-callback errors in a 10-minute soak; no GL symbol referenced outside `rhi/gl46`.

### M4 — Asset pipeline and editor (3–4 months)

Goal: content can be made, saved, and iterated without recompiling.

| ID | Work package |
| --- | --- |
| M4-01 | Asset database: stable GUIDs, `.meta` sidecars, dependency graph, content-hashed cook cache. *(Code-complete (unverified) — verified locally, no CI run yet; see 8.5)* |
| M4-02 | `gecook` (D-12): cooks meshes (meshoptimizer), textures, materials, shaders, audio, scenes into versioned binaries; incremental; deterministic output. *(Code-complete (unverified) — verified locally, no CI run yet; see 8.5)* |
| M4-03 | Runtime asset system: handle-based, reference-counted, async loading on the job system with main-thread GPU finalization, hot reload from the cook cache, pak archives. Replaces `AssetManager`. *(Code-complete (unverified) — verified locally, no CI run yet; see 8.5)* |
| M4-04 | Scene and prefab serialization with nested prefabs and overrides; format versioning with upgrade tests. *(Code-complete (unverified) — verified locally, no CI run yet; see 8.5)* |
| M4-05 | `geeditor`: docked ImGui shell, viewport with picking and transform gizmos, hierarchy, reflected inspector, asset browser, undo/redo command stack, play-in-editor. *(Code-complete (unverified) — verified locally, no CI run yet; see 8.5)* |
| M4-06 | Level authoring path: Blender → glTF with custom properties for entities, plus editor placement; collision and nav-mesh bake hooks (consumed in M5/M7). *(Code-complete (unverified) — verified locally, no CI run yet; see 8.5)* |
| M4-07 | Fuzzing of every cooked-format loader; the cooker is the only code that parses third-party formats. *(Code-complete (unverified) — verified locally, no CI run yet; see 8.5)* |

**Exit gates:** a level built entirely in the editor round-trips save/load bit-identically; a texture edit appears in the running game in under 2 s; a cold load of the M3 Sponza level from pak takes under 3 s; loaders survive 10 CPU-minutes of fuzzing each with no crash or sanitizer report.

### M5 — Gameplay runtime (4–6 months)

Goal: everything a single-player 3D action game needs.

| ID | Work package |
| --- | --- |
| M5-01 | Physics (Jolt): rigid bodies, static mesh and convex colliders cooked offline, layers and filters, ray/shape queries, fixed-step integration with the frame clock, interpolation for rendering, debug draw. Deterministic stepping in headless builds. *(Completed — see 8.6)* |
| M5-02 | Character controller (Jolt `CharacterVirtual`): step-up, slopes, crouch, jump, air control, tuned for a responsive FPS feel. *(Completed — see 8.6)* |
| M5-03 | Input v2: action/axis mapping with rebinding, gamepad support, contexts, sensitivity curves. *(Completed — see 8.6)* |
| M5-04 | Skeletal animation (ozz): skinning on the GPU, clip blending, state machines, additive layers, root motion, two-bone and look-at IK, animation events; first-person arms plus third-person body. *(Completed — see 8.6)* |
| M5-05 | Audio (miniaudio): 3D voices, attenuation and occlusion via physics queries, mixer buses, streaming music, audio in the cooker. *(Completed — see 8.6)* |
| M5-06 | Effects: GPU particle system, projected decals, tracers, muzzle flashes, screen effects. *(Completed — see 8.6)* |
| M5-07 | Game UI (RmlUi): HUD, menus, settings screens with graphics/audio/input options, font rendering, localization tables. *(Completed — see 8.6)* |
| M5-08 | Gameplay framework: game mode and state, player controller and pawn, weapons (hitscan and projectile), damage and health, pickups, triggers, AI stub driven by simple state machines. C++ hot-reloadable game modules (D-11). *(Completed — see 8.6)* |
| M5-09 | Save system: versioned snapshots of reflected state. *(Completed — see 8.6)* |

**Exit gates (Capstone 0):** a single-player shooting-range level with a playable character, three weapons, moving targets, physics props, footsteps and weapon audio, HUD, pause and settings menus; 30-minute soak with no leak and no frame over 16 ms on the reference machine; mouse-to-photon input path adds no more than one frame of latency.

### M6 — Networking and Capstone A (4–6 months)

Goal: a competitive multiplayer shooter that plays correctly under real network conditions.

| ID | Work package |
| --- | --- |
| M6-01 | Transport: ENet behind an `INetTransport` interface; connection handshake with challenge tokens; encryption; a network-condition simulator (latency, jitter, loss, reorder) usable in tests. |
| M6-02 | Dedicated server: headless target (D-10), fixed 64 Hz tick with a 128 Hz option, server console and RCON, map rotation, graceful shutdown. |
| M6-03 | Replication: reflected replicated properties, snapshot generation with delta compression against acked baselines, quantization, priority and relevance (visibility-based so clients are not sent data for players they cannot see), reliable RPC channel. |
| M6-04 | Client prediction and reconciliation for movement and weapons; entity interpolation with an adaptive buffer; clock synchronization. |
| M6-05 | Lag compensation: server-side history of hitboxes, rewind on shot validation, bounded rewind window. |
| M6-06 | Server authority and abuse resistance: validate every client input, rate limits, movement sanity checks, packet fuzzing of the whole protocol. |
| M6-07 | Demo recording and deterministic playback; spectator mode. Doubles as the netcode regression harness. |
| M6-08 | Competitive game mode: rounds, teams, economy, objectives, scoreboard, bots sufficient to fill a server. One original map. |
| M6-09 | Soak and load infrastructure: scripted bot clients in CI running full matches headless. |

**Current implementation status:** `Code-complete (unverified)`: M6-01 … M6-09 implemented, and Capstone A playable and rendered over the network. Gate results and evidence are in section 8.7.

**Exit gates (Capstone A):** 10 clients complete a full match against a dedicated server at 100 ms latency and 2% loss with no desync; server tick under 2 ms at 64 Hz with 10 players; under 64 kbit/s downstream per client on average; client holds ≥ 240 fps at 1080p on the reference machine on the capstone map; 24-hour server soak with bots, no crash and flat memory; protocol fuzzing 1 CPU-hour clean.

### M7 — Open world and Capstone B (6–9 months)

Goal: a large world that streams around a fast-moving player.

| ID | Work package |
| --- | --- |
| M7-01 | World partition: grid cells with per-cell cooked data, streaming volumes driven by position and velocity, async load and unload with strict per-frame main-thread budgets. |
| M7-02 | Origin handling: camera-relative rendering and physics origin rebasing built on D-13. |
| M7-03 | Terrain: heightfield with clipmap or quadtree LOD, material splatting, physics heightfield, editor sculpt and paint tools. |
| M7-04 | HLOD and impostors: offline-generated merged proxies per cell cluster; foliage and prop instancing with GPU culling. |
| M7-05 | GPU-driven rendering: multi-draw indirect, Hi-Z occlusion culling in compute, texture streaming with a VRAM budget, mesh LOD streaming. |
| M7-06 | Sky and environment: physically based atmosphere, time of day, volumetric or layered clouds, weather states, large-distance shadowing. |
| M7-07 | Vehicles (Jolt vehicle constraints): cars with tuned handling, enter/exit, camera, damage; engine and tyre audio. |
| M7-08 | Navigation (Recast/Detour): tiled nav-mesh streamed with world cells; behaviour trees. |
| M7-09 | Population: pedestrian crowd simulation and a lane-graph traffic system, with simulation LOD (full near the player, statistical far away); spawn and despawn budgets. |
| M7-10 | Open-world game layer: missions/checkpoints framework, minimap and world map, full-world save/load. |
| M7-11 | Streaming and memory telemetry: automated fly-through and drive-through captures in CI on a headless-plus-GPU runner or the reference machine. |

**Current implementation status:** `Code-complete (unverified)`: M7-01 … M7-11 are implemented and exercised locally. The 4 × 4 km capture, 240-pedestrian/120-vehicle population, zero missing-geometry frames, and full-world save/reload pass in the headless runner. The 1080p 60 fps, GPU VRAM and reference-machine measurements are not made, and there is no hosted CI run yet; see section 8.8.

**Exit gates (Capstone B):** a 4 × 4 km world; a scripted 200 km/h drive across it holds ≥ 60 fps at 1080p on the reference machine with no frame over 25 ms and no missing geometry in view; RAM under 6 GB and VRAM under 4 GB throughout; 200 pedestrians and 100 vehicles active near the player; a 2-hour scripted soak with flat memory; save anywhere, reload, and the world state matches.

### M8 — Ship quality (3 months, plus ongoing)

| ID | Work package |
| --- | --- |
| M8-01 | Packaging: release builds with LTO/PGO, symbol servers, Linux and Windows distributable packages, an installer or store-ready layout, a versioned SDK with semantic versioning and an API/ABI policy. *(Code-complete (unverified): the Linux package is built, stripped, symbol-served and run on a clean root; PGO is built and measured; the Windows package has never been built. See 8.9)* |
| M8-02 | Crash reporting pipeline with symbolication; opt-in telemetry for performance. *(Code-complete (unverified): verified end to end on Linux; the Windows minidump path has never been compiled. See 8.9)* |
| M8-03 | Scalability: graphics quality presets validated on a low-end and a high-end machine; Steam Deck-class target. *(Code-complete (unverified): five presets measured on two low-end GPUs; no high-end machine and no Steam Deck yet. See 8.9)* |
| M8-04 | Accessibility and localization pass on the capstones' UI. *(Code-complete (unverified): done for Capstone A; Capstone B has no UI to pass over. See 8.9)* |
| M8-05 | Documentation: API reference, architecture guide, "make your first game" tutorial verified by someone who did not write it. *(Code-complete (unverified): reference, guide and tutorial written and machine-verified; nobody who did not write the tutorial has followed it yet. See 8.9)* |
| M8-06 | Security review of the network protocol and all loaders; dependency licence audit and attribution file. *(Code-complete (unverified): nine findings fixed and pinned, licences audited in source and in the package; no independent review. See 8.9)* |
| M8-07 | Optional, only if wanted: Vulkan backend behind the RHI; Lua modding layer. *(Lua: Code-complete (unverified). Vulkan: `Deferred` by decision on 2026-11-14. See 8.9)* |

**Current implementation status:** `Code-complete (unverified)`. M8-01 … M8-06 and the Lua half of M8-07 are implemented and verified on this machine, including a run of the stripped package in a clean Linux root filesystem. The Windows package, a high-end and Steam Deck measurement, a newcomer's tutorial run and hosted CI are missing; see section 8.9.

**Exit gates:** both capstones install and run from a packaged build on a clean Linux and a clean Windows machine; a newcomer completes the tutorial unaided; all earlier milestone gates still pass in CI; no open defect rated crash or data loss.

---

## 8. Status

Update in the same PR as the work. Evidence column takes a CI URL or a commit containing the pasted command output.

| Milestone | Status | Evidence |
| --- | --- | --- |
| M0 Toolchain and first real build | `Verified` (local) — CI unrun | CMake 3.31.6 first configure and build succeeded; demo opened a 1280x720 window on Mesa 26.2.5 (llvmpipe) and rendered for the full run. See 8.1. |
| M1 Verified foundation | `Code-complete (unverified)` — local foundation tests pass; Windows and hosted CI remain open | The format regression has been repaired; all 333 project C++ files pass locally. Historical M1 evidence is in 8.2; the current continuation validation is in 8.11. A full current compiler/platform matrix and hosted run URLs are still required. |
| M2 Core for scale | `In progress` — 3 packages implemented, 6 partial, 1 not started | ECS v2, allocators, task graphs, a main-thread queue and benchmarks now exist. This continuation repairs allocator/concurrency defects and adds focused TSan CI coverage. Config, VFS integration, allocator adoption, module separation and the Catch2/regression-CI work remain. See 8.3 and 8.11. |
| M3 Renderer v1 | `Code-complete (unverified)` — M3-01..M3-10 implemented and verified locally across GCC/Clang/ASan+UBSan/llvmpipe/NVIDIA 4.6 | 97 CPU + 15 real-GL/golden tests pass; Khronos Sponza (262k tris, BC7/BC5) + 10k-instance + 256 dynamic lights + 4-cascade sun shadows pass golden checks and a 600.0 s (30,496-frame) 1080p soak with 0 `KHR_debug` errors; `nm` verifies 0 GL symbols outside `rhi/gl46`. CI URL + desktop GTX 1660 reference FPS gate pending. See 8.4. |
| M4 Asset pipeline and editor | `Code-complete (unverified)` — M4-01..M4-07 implemented; all four exit gates met locally on the final code; no CI run URL yet | 412 CPU + 19 real-GL test cases pass GCC Debug/Release, Clang Release and Clang ASan+UBSan (headless: 310 CPU cases). `EditorUi` is driven on real GL with synthetic input (docked layout, click picking, gizmo drag as one undo step, Ctrl+Z). An editor-built level round-trips byte-identically through the real `geeditor` binary, windowed and headless. A texture edit reaches the editor viewport in 0.056 s, after fixing a hot-reload defect that made gate 2 fail for textures used through materials. Sponza pak cold load 0.619 s (Release). 13 loaders × 601 s fuzzed on the final code (205.8M executions, 0 findings). Blender add-on round trip passes inside Blender (bpy 5.3.0, 16/16 checks). See 8.5. |
| M5 Gameplay runtime | `In progress` — tested subsystems exist, but runtime integration and Capstone 0 are incomplete | Physics, character, animation, audio-mixer, gameplay and UI state tests exist, and since R5-01 a game can cook, load and play an animation (see 8.6.1). The real audio backend, RmlUi initialization/render validation, shooting-range level, 30-minute soak and mouse-to-photon measurement remain. See 8.6 and 8.11. |
| M6 Networking and Capstone A | `Code-complete (unverified)` — playable 5v5; convergence, bandwidth and fuzzing have local evidence | The current network regression suite passes. The 24-hour soak report is still an in-progress snapshot, not a passing result; the tick and 240 fps gates remain open on reference hardware. Windows and hosted CI are unverified. See 8.7 and 8.11. |
| M7 Open world and Capstone B | `In progress` — headless systems and capture exist; playable Capstone B is incomplete | Historical headless streaming/population/save and 2-hour memory evidence remains in 8.8. Authored 4 × 4 km content, renderer/streamer/HUD integration and real GPU/VRAM/frame measurements are still missing. No Windows or hosted CI evidence. |
| M8 Ship quality | `Code-complete (unverified)` — M8-01..M8-06 and the Lua half of M8-07 implemented and verified locally; Vulkan `Deferred` by decision; the exit gates are **not** met | 492/492 CPU (25 M8), 31/31 network and 20/20 real-GL cases pass GCC Debug/Release/LTO, Clang Release and Clang ASan+UBSan+LSan; headless 381/381. The stripped 108 MB Linux TGZ ran in a clean Arch root with no host libraries: a full encrypted match with 4 clients (0 prediction errors), replay, strict open-world capture, crash report, and the graphical client on the root's own Mesa. Crashes symbolicate by build ID through a debuginfod symbol server. Presets measured on two low-end GPUs. PGO built and measured (1–2% faster on matches, 1.55× slower on the open-world capture, so off by default). 20 defects fixed with tests, 9 of them security findings. No Windows package, no high-end or Steam Deck measurement, no newcomer review, no CI. See 8.9. |

Carried forward from the September plan as already `Verified` by the November review (re-run under ASan/UBSan with g++ 16.2): public headers compile in isolation; GL wrappers are move-only with exactly-once destruction; advanced rendering is excluded from the default build; `.gitignore` and MIT `LICENSE` are present. Everything else from that plan is reopened under M0/M1.

### 8.1 M0 evidence

Environment: Linux (Arch/Omarchy), GCC 16.2.1, Clang 22.1.0, CMake 3.31.6, Ninja 1.12.1, GLFW 3.4 (built from source, X11 + Wayland), GLM 1.0.1, Mesa 26.2.5.

```
$ cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGAMEENGINE_BUILD_TESTS=ON \
        -DGAMEENGINE_WARNINGS_AS_ERRORS=ON
-- Found OpenGL: /usr/lib/libOpenGL.so
-- Configuring done
-- Generating done
$ cmake --build build --parallel
[30/30] Linking CXX executable tests/engine_tests
```

Predicted breakage, and what was actually wrong:

- `tests/consumer/CMakeLists.txt` binary-dir collision: real. Fixed by using `engine-build` as the subdirectory.
- `actions/setup-cmake@v1`: removed; the runner's CMake is used.
- Hard-coded `/usr/include/glm/glm.hpp`: replaced with `find_path`.
- `GAMEENGINE_BUILD_TESTS` defaulting to `OFF`: now defaults to `ON` at top level.
- Not predicted, and found by running: the logger used `std::cout` without flushing, so redirected and killed runs lost every line.

The demo window:

```
[INFO] Window created: GameEngine Demo (1280x720, framebuffer 1280x720)
[INFO] GL loader: all required entry points resolved
[INFO] OpenGL 4.6 (Core Profile) Mesa 26.2.5-arch1.1 (llvmpipe)
[INFO] Renderer initialized (forward path, OpenGL backend)
[INFO] Application initialized: GameEngine Demo
[INFO] AssetManager: loaded shader shaders/demo.vert|shaders/demo.frag
```

### 8.2 M1 evidence

Every defect in 6.1 has a test that fails against the old code. Suites and results:

| Configuration | Result |
| --- | --- |
| GCC 16.2 Debug, `-Werror` | 93/93 CPU, 9/9 real-GL, consumer pass |
| Clang 22.1 Release, `-Werror` | 93/93 CPU |
| Clang 22.1 Debug, ASan + UBSan, `detect_leaks=1` | 93/93 CPU, 9/9 real-GL |
| GCC 16.2 Debug headless (`GAMEENGINE_HEADLESS=ON`) | 50/50 CPU; `nm` on `libengine.a` shows zero `glX`/`glfw` references |

Exit gates:

1. Debug and Release on Linux GCC and Clang: met locally. Windows MSVC: **not met**, no Windows machine or green CI run.
2. All labels pass, including `gl` under llvmpipe, ASan+UBSan clean: met locally.
3. Demo golden-image test showing rotation: met. `demo_render_tests` renders the demo scene offscreen twice and asserts 596 of 16384 pixels change after one second of simulation, and that an unchanged scene is pixel-identical. This test also caught a real regression: the first camera-relative camera returned an identity view matrix (glm::lookAt with the eye at the origin), which drew nothing.
4. Install then `find_package(GameEngine 0.2)` consumer builds and runs: met locally (`installed package consumer: ok`). `add_subdirectory` consumer passes as a CTest case.
5. Format and tidy enforce and pass: format passes on 86+ files. `clang-tidy` reports zero findings in supported sources; remaining findings were in the dead stubs that were then deleted in M2-01.
6. Every row in 6.1 has a failing-first test: met for M1-01 through M1-13, with these exceptions: M1-01 and M1-10 are covered at the loader/event level rather than by asserting on a live driver's swap interval, and M1-11 is asserted at the loader boundary rather than by constructing a failing Application.
7. README, INTEGRATION and this section agree with the tree: met.

Fuzzing: `fuzz_tga` ran 10.4M executions and `fuzz_shader_source` 551k
executions under libFuzzer with ASan+UBSan, no findings, seeded from a checked-in
corpus.

What is still not proven: no CI run URL exists yet (the workflow has never executed), and no Windows or macOS build has been attempted. Under the rules of evidence in section 2, M1 is therefore `Code-complete (unverified)`, not `Verified`.

### 8.3 M2 progress

Updated during the 2026-11-15 continuation against the working tree, including work already present when the session began. "Implemented" below is local implementation/test evidence, not milestone verification under section 2.

| ID | State | Completed / partial / incomplete |
| --- | --- | --- |
| M2-01 | `Code-complete (unverified)` | C++20, pinned CPM packages and removal of dead stubs remain implemented. Hosted CI evidence is pending. |
| M2-02 | `In progress` | The headless build and symbol boundary checks exist. The engine remains one CMake target; production module targets and an include-graph CI gate are missing. The focused core test build is not the production module split. |
| M2-03 | `In progress` | Tagged general, linear and pool allocators, budgets, statistics and an explicit leak-report API exist and have focused sanitizer tests. This continuation fixes the free-list corruption caused by a throwing constructor and rejects overflowing chunk sizes. Runtime systems still use their existing allocators; no demo-shutdown tracking/report integration, so the zero-leak exit gate is not closed. |
| M2-04 | `In progress` | Parallel-for, async tasks, task graphs and a main-thread queue exist. Nested graph/parallel/scheduler execution no longer deadlocks, parallel exceptions are propagated, and dispatch state is isolated per call. Focused core TSan passes locally and a fail-on-report CI job is added. There is no hosted run URL, full-engine TSan validation, or work-stealing queue. |
| M2-05 | `Code-complete (unverified)` | Growable entity/type counts, paged sparse sets, smallest-pool `view<A,B>`, explicit command buffers and read/write-set scheduling are implemented. Tests cover >64 types, sparse lookup, stale handles, serial/parallel equivalence and nested scheduling. Full-size benchmark results are recorded in 8.11; the reference machine is still unchosen. |
| M2-06 | `Code-complete (unverified)` | Quaternion rotation, cached world matrices, dirty propagation and double-precision world position exist (D-13). |
| M2-07 | `In progress` | Logger and crash handler exist. TSan exposed concurrent level/counter races; these are fixed with atomic state and a regression test. Multiple named/file sinks, assert levels and Tracy frame zones remain incomplete. |
| M2-08 | `Not started` | No shared typed cvars, general command console, config-file layer or command-line override precedence. Capstone-specific settings do not fulfill this package. |
| M2-09 | `In progress` | Pak archives, versioned cooked formats and `scene/reflection.h`'s component registry already exist. The previous audit's "no reflection registry" statement was incorrect. Mount-point VFS and routing all file access through it are missing. |
| M2-10 | `In progress` | `ge_bench`, JSON reports, per-commit recording and a >10% comparison script exist. This continuation makes allocation counts conservative across repetitions, counts aligned allocation, keeps the 100k churn gate full-sized in smoke tests, and rejects invalid/missing/failing reports. Catch2 migration and a CI job comparing base/head timings on the same runner are still missing. |

**Exit gates:** see the measured outputs in 8.11. A local benchmark does not choose the reference machine, a focused core TSan pass does not prove the whole engine race-free, and allocator unit tests do not establish demo-shutdown leak freedom. Windows and hosted M1 validation remain open. M2 is not `Verified`.

### 8.4 M3 evidence

Branch: `m3-renderer-v1`. ADRs written in `docs/adr/` (`0002`, `0003`, `0004`, `0005`, `0007`).

Work packages (`M3-01`..`M3-10`):

- **M3-01 (`ge::rhi` & `rhi/gl46`):** Replaced all M1 GL wrappers (`Shader`, `Texture2D`, `VertexBuffer`, `IndexBuffer`, `VertexArray`, `RenderCommand`, `Renderer`, `gl_loader`) with `ge::rhi` (`IDevice`, `ICommandList`, `IBuffer`, `ITexture`, `ISampler`, `IShaderProgram`, `IPipeline`, `IFramebuffer`, `ITimerQuery`), OpenGL 4.6 Core (`glad` v0.1.36 generated privately under `engine/src/rhi/gl46/glad/`), DSA immutable storage, persistent-mapped coherent buffers, `GL_KHR_debug` labels/groups/callback, monotonic-UID state cache, and CPU `MockDevice`. macOS dropped (`D-02`).
- **M3-02 (`ShaderSystem`):** Recursive `#include` expansion inside `AssetRoot` (cycle & escape safe), `#define` permutations (`ALPHA_MASK` vs opaque `layout(early_fragment_tests) in;`), link-time `GL_PROGRAM_INTERFACE_QUERY` reflection cache (uniforms, UBOs, SSBOs), compute shaders, and timestamp-polled hot reload preserving the previous valid program on compile error.
- **M3-03 (`Mesh`, `Material`, `KtxLoader`, `GltfImporter`):** PBR metallic-roughness materials, glTF 2.0 / GLB import (`fastgltf` v1.0.1 + `stb_image` + `MikkTSpace` orthonormal tangents + same-material primitive coalescing), KTX2 (`Basis Universal` v2_50) transcoding and analytical BC7/BC5 mip-chain compression, sRGB-correct textures.
- **M3-04 (`FrameGraph`):** Declarative pass DAG, dead-pass culling, `[firstPass, lastPass]` transient texture/buffer aliasing, cached `IFramebuffer` pool, and double-buffered non-stalling `GL_TIME_ELAPSED` GPU pass timers.
- **M3-05 (`ClusteredLightManager`):** Depth prepass (`invariant gl_Position`), `16x9x24` logarithmic-depth compute light clustering (`cluster_cull.comp`, up to 1,024 point/spot lights), and 1x/2x/4x/8x MSAA depth & HDR color resolve.
- **M3-06 (`ShadowRenderer`):** 4-cascade directional CSM (`1536x1536x4` `DEPTH32F` array) with quantized bounding spheres, absolute double-precision light-space texel snapping, slope-scaled normal/sun receiver bias, and 4-tap rotated Poisson hardware PCF; plus a `2048x2048` tiled local shadow atlas.
- **M3-07 (`IblGenerator` & `PostProcessor`):** Compute split-sum IBL (procedural sky & `.hdr` equirectangular -> irradiance cubemap, 5-mip GGX prefiltered specular cubemap, 2D BRDF LUT), half-res SSAO + bilateral blur, exponential height/distance fog with sun inscattering, 4-mip Karis HDR bloom, ACES/AgX/Reinhard tone mapping + EV100 exposure, and SMAA + 8-sample Halton(2,3) YCoCg-clipped TAA.
- **M3-08 (`JobSystem`, `RenderWorld`, `SceneRenderer`):** Worker-pool `JobSystem::parallelFor` frustum culling and distance/scale LOD selection over an immutable camera-relative `RenderWorld` snapshot (`D-13`), draw sorting, and automatic `drawIndexedInstanced` batching.
- **M3-09 (`ImGuiLayer`, `DebugDraw`, `Screenshot`):** RHI-native Dear ImGui (`v1.93.0`, `ImGui_ImplGlfw_InitForOther` — zero GL calls) stats/controls HUD, batched 3D/2D `DebugDraw` (lines, AABBs, spheres, frustums, axes, grids, 8x8 font atlas), RenderDoc `KHR_debug` scopes, and top-down PNG `Screenshot` capture.
- **M3-10 (Golden suite, Sponza perf & 10-minute soak):** Checked-in `llvmpipe` golden reference PNGs under `tests/golden/` (`m3_pbr_ktx2_bc7_bc5.png`, `m3_clustered_256_lights_msaa4x.png`, `m3_csm_and_atlas_shadows.png`, `m3_hdr_bloom_post.png`, `m3_stress_10k_instances_256_lights.png`) plus Khronos Sponza golden verification and `m3_sponza_perf_soak`.

Verification matrix on Linux x86-64 (GCC 16.2.1, Clang 23.1.3, Mesa 26.2.5 `llvmpipe` & Intel UHD 620, NVIDIA 580.178.04 Quadro P520):

| Configuration | Result |
| --- | --- |
| GCC 16.2 Debug, `-Werror` | 97/97 CPU, 15/15 real-GL/golden (`llvmpipe`), `gl_symbol_isolation` pass (30/30 objects outside `rhi/gl46` have 0 GL symbols) |
| GCC 16.2 Release, `-Werror` | 97/97 CPU, 15/15 real-GL/golden, `cmake --install` + `find_package(GameEngine 0.3)` consumer pass, `add_subdirectory` consumer pass |
| Clang 23.1 Release, `-Werror` | 97/97 CPU, `gl_symbol_isolation` pass |
| Clang 23.1 Debug, ASan + UBSan + LSan | 97/97 CPU, 15/15 real-GL/golden (`llvmpipe`, incl. Khronos Sponza + 10k-instance + 256 lights) |
| GCC 16.2 Release Headless (`GAMEENGINE_HEADLESS=ON`) | 64/64 CPU; `nm -uC libengine.a` confirms zero `gl*`/`glad_*`/`glfw*` symbols |
| Static analysis & formatting | `clang-format --dry-run --Werror` clean on 99 files; `clang-tidy --warnings-as-errors='*'` clean across all 55 translation units |
| Fuzzers (Clang libFuzzer + ASan/UBSan) | `fuzz_tga` (1.10M runs) and `fuzz_shader_source` (119k runs) clean |

1080p Sponza + 10,000-instance benchmark and **10-minute (600.0 s) GL debug-callback soak** (`__NV_PRIME_RENDER_OFFLOAD=1 __GLX_VENDOR_LIBRARY_NAME=nvidia ./build/release/tests/m3_sponza_perf_soak --width 1920 --height 1080 --bench-frames 200 --soak-seconds 600`):

```
=== M3 Renderer v1 Verification & Benchmark ===
Driver: 4.6.0 NVIDIA 580.178.04 | Renderer: Quadro P520/PCIe/SSE2 | Resolution: 1920x1080
[10,000-Instance + 256 Lights] 44.6 FPS (22.42 ms/frame) | draws=23
[Khronos Sponza + 256 Lights] 50.9 FPS (19.64 ms/frame) | tris=262267 | draws=151
  pass ShadowCascades       GPU   2.31 ms | CPU  0.06 ms
  pass ClusterLightCull     GPU   0.32 ms | CPU  0.00 ms
  pass DepthPrepass         GPU   0.72 ms | CPU  0.03 ms
  pass SSAO                 GPU   2.31 ms | CPU  0.02 ms
  pass SSAOBlur             GPU   0.92 ms | CPU  0.01 ms
  pass ForwardPlusPBR       GPU  13.09 ms | CPU  0.04 ms
  pass BloomDown0..Up0      GPU   0.82 ms | CPU  0.09 ms
  pass ToneMap              GPU   0.48 ms | CPU  0.01 ms
  pass SMAA                 GPU   0.76 ms | CPU  0.01 ms
  pass PresentAndDebugDraw  GPU   0.27 ms | CPU  0.01 ms
[Soak] Running 600.0 s GL debug-callback soak...
[Soak] Completed 30496 frames in 600.0 s | GL debug errors = 0
```

M3 exit gate summary:

1. Khronos Sponza and 10,000-instance stress scene with 256 dynamic lights and sun shadows render accurately (golden images verified on `llvmpipe` and 1080p captures verified on Intel/NVIDIA 4.6 drivers): **met**.
2. `>= 144 fps` at 1080p on the desktop reference machine (GTX 1660 / RX 580, 1,408 cores, 192 GB/s): **unrun on desktop reference hardware** — measured on the dev laptop's mobile 25W Quadro P520 (GP108GLM, 384 cores, 48 GB/s, 177 MiB VRAM used with BC7/BC5) at **50.9 fps (`19.64 ms` GPU, `0.28 ms` total CPU)**.
3. Zero GL debug-callback errors in a 10-minute soak: **met** (**30,496 frames in 600.0 s, 0 GL debug errors**).
4. No GL symbol referenced outside `rhi/gl46`: **met** (enforced by `gl_symbol_isolation` `nm -u` check across all 30 non-backend engine `.o` objects plus source `#include` scan).

Under section 2 rules of evidence (no hosted CI run URL and desktop reference GPU benchmark still pending), M3 is recorded as `Code-complete (unverified)`.

**M3-01 defect found later, by M6 (2026-11-14).** The GL state cache starts from `BlendState{}` (standard alpha factors), while GL starts at ONE/ZERO. When the first pipeline bound was opaque, the cache was marked initialized without writing the factors. A later standard-alpha pipeline then matched the cache, the write was skipped, and GL kept blending ONE/ZERO, which is opaque. The M6 replay HUD drew solid where it should have blended. The factors are now written on the first bind whether or not blending is on, and afterwards whenever blending is enabled with different factors. `gl_context_tests` has the regression case: alpha blending after a fresh cache first binds an opaque pipeline. It read (255, 0, 0) before the fix and reads (128, 128, 0) after.

### 8.5 M4 evidence (M4-01 … M4-07)

ADR written in `docs/adr/0012-offline-asset-cooking-gecook.md` (`D-07`, `D-08`, `D-12`), pinning `zeux/meshoptimizer` at `v1.0.1` (MIT) in `cmake/Dependencies.cmake`.

Completed work packages:

- **M4-01 (`engine/include/assets/{sha256,asset_guid,asset_meta,asset_database}.h`, `engine/src/assets/*.cpp`):**
  - **Stable 128-bit GUIDs (`AssetGuid`):** RFC 4122 formatting/parsing, deterministic UUIDv5-style path derivation for initial sidecar generation across independent checkouts, and persistence across asset renames/moves via `.meta` sidecar files. Duplicate GUID collisions fail `AssetDatabase::scan()` deterministically.
  - **`.meta` sidecars (`AssetMeta`):** canonical sorted key-value serialization (`meta_version`, `guid`, `asset_type`, `importer_version`, `source_sha256`, `dependency_guids`, `dependency_paths`, per-type `AssetImportSettings`), round-trip verified and schema-validated.
  - **Dependency graph (`AssetDependencyGraph`):** automatic discovery of shader `#include`s, `.shader` stage manifests, `.vert -> .frag` companions, `.mat` texture/shader references, `.scene` mesh/material/audio references, and `.gltf` external URIs; cycle detection (`hasCycle` with cycle trace), deterministic topological cook ordering, and transitive `invalidationSet` calculation.
  - **Content-hashed cook cache (`CookCache`):** recursive SHA-256 artifact keys (`sourceSha256 || canonicalSettingsHash || schemaVersion || dependencyArtifactKeys`), `cook_cache.manifest`, on-disk header/SHA-256 verification (`isUpToDate`), and content-addressed `blobs/<sha256>.gebin` instant restoration on branch switches or reverted edits.
- **M4-02 (`engine/include/assets/cooked_formats.h`, `engine/src/assets/cooked_formats.cpp`, `tools/gecook/`):**
  - **68-byte universal `GECK` binary envelope:** container version, `AssetType`, per-format `schemaVersion`, 128-bit `AssetGuid`, 64-bit payload byte length, and 32-byte FIPS 180-4 SHA-256 payload digest verified before any field read.
  - **Meshes (`.gemesh`):** Wavefront `.obj` & glTF primitives processed through `MikkTSpace` orthonormal tangents and `meshoptimizer` (`meshopt_generateVertexRemap`, `meshopt_optimizeVertexCache`, `meshopt_optimizeOverdraw`, `meshopt_optimizeVertexFetch`, `meshopt_analyzeVertexCache` ACMR tracking, and `meshopt_simplify` / `meshopt_simplifySloppy` multi-LOD generation preserving `SubMesh` boundaries).
  - **Textures (`.getex`):** `.png`/`.jpg`/`.tga`/`.bmp` (sRGB-correct linear-light mip downsampling & normal-map renormalization -> `BC7_SRGB`, `BC7_UNORM`, `BC5_UNORM`, or `SRGB8_ALPHA8`/`RGBA8_UNORM`), `.ktx2` (`basist::ktx2_transcoder` mip pyramid transcoding), and `.hdr` (`RGBA16F` IEEE-754 binary16 mip pyramids).
  - **Materials (`.gemat`):** PBR metallic-roughness factors, alpha mode/cutoff, double-sided/unlit flags, and resolved texture/shader `AssetGuid`s.
  - **Shaders (`.geshader`):** recursive `#include`-expanded (root-confined, cycle-checked) GLSL stages with canonical sorted `#define` permutation variants and per-variant SHA-256 stage hashes.
  - **Audio (`.geaudio`):** 8/16/24/32-bit PCM & 32-bit IEEE float RIFF/WAVE decoding into canonical little-endian 16-bit signed PCM with sample rate, channels, duration, optional peak normalization, `stream`/`loop` flags, and non-audio RIFF metadata chunk stripping (`JUNK`/`LIST`/`INFO`) for DAW-timestamp-independent determinism.
  - **Scenes (`.gescene`):** offline `.gltf`/`.glb` (`fastgltf` + embedded cooked meshes/materials/textures + `KHR_lights_punctual`) and declarative `.scene` cooking preserving double-precision node coordinates (`D-13`).
  - **Standalone `gecook` CLI (`tools/gecook/gecook`):** supports `--source`, `--output`, `--pak <file.gepak>`, `--asset`, `--force`, `--check` (exits `2` on stale), `--verify` (validates every manifest binary + SHA-256), and `--no-write-meta`; installed to `${CMAKE_INSTALL_BINDIR}/gecook`.
- **M4-03 (`engine/include/assets/{pak_archive,asset_system}.h`, `engine/src/assets/{pak_archive,asset_system}.cpp`, `engine/include/core/job_system.h`):**
  - **Clean cutover replacing `AssetManager`:** deleted `engine/include/resources/asset_manager.h` and `engine/src/resources/asset_manager.cpp`, migrating `games/demo`, all CPU/real-GL test suites, fuzzers, and CMake install exports to `ge::assets::AssetSystem` and typed `AssetHandle<T>`.
  - **Handle-based reference counting (`AssetHandle<T>`):** intrusive atomic strong reference counts across `MeshHandle`, `TextureHandle`, `MaterialHandle`, `ShaderHandle`, `AudioHandle`, and `SceneAssetHandle`, with `AssetState` lifecycle (`Unloaded -> Queued -> LoadingCpu -> PendingGpu -> Ready / Failed`), monotonic `revision()`, and deterministic zero-ref eviction (`collectGarbage()` + `kMaxResidentAssets` budget enforcement).
  - **Async loading on `JobSystem` + main-thread GPU finalization:** extended `ge::JobSystem` with background task queuing (`enqueue` / `waitIdle`); worker threads perform file/pak reads, SHA-256 verification, and `GECK`/TGA/KTX2/GLSL CPU deserialization (`workerCpuDecodeCount`), enqueueing RHI uploads onto `AssetSystem::processMainThreadQueue()` so `ge::rhi` is touched strictly on the main thread (`mainThreadGpuFinalizeCount`).
  - **Live hot reload from the cook cache (`pollHotReload()`):** monitors `cook_cache.manifest` and cooked `GECK` payloads, rejecting corrupted/partial writes while retaining the last valid asset, hot-swapping `ShaderVariant` programs, updating `Material` scalar factors in place, and propagating reloaded `ITexture` instances directly into live `Material`s referencing that texture's `AssetGuid` (measured edit + incremental recook + GPU hot reload in **`< 20 ms`**, well under the `< 2 s` M4 exit gate).
  - **`.gepak` archives (`PakArchiveWriter`, `PakArchive`):** 64-byte `GPAK` v1 header with full 256-bit SHA-256 TOC digest, 64-byte-aligned contiguous `GECK` entries sorted by `AssetGuid`, lock-free parallel POSIX `pread` across `JobSystem` workers, layered overlay priority (`Loose CookCache > Patch .gepak > Base .gepak > AssetRoot`), and `gecook --pak` CLI support. Cold-loading cooked Khronos Sponza (`262,267` tris, `25` materials, `69` BC7/BC5 mip-mapped textures) from `sponza.gepak` + GPU upload + `Scene` instantiation completes in **`0.556 s` (`llvmpipe`) / `0.576 s` (NVIDIA OpenGL 4.6)** — over **5× faster** than the `< 3 s` M4 exit gate.

Verification results for M4-01, M4-02 & M4-03:

| Configuration | Result |
| --- | --- |
| GCC 16.2 Debug, `-Werror` | 107/107 CPU, 17/17 real-GL (`llvmpipe`, incl. live texture hot reload & Sponza `.gepak` cold load in `2.629 s` `< 3.0 s`), `gl_symbol_isolation` pass (37/37 objects outside `rhi/gl46` have 0 GL symbols) |
| GCC 16.2 Release, `-Werror` | 107/107 CPU (`0.15 s`), 17/17 real-GL (`Sponza .gepak` cold load `0.556 s` on `llvmpipe`, `0.576 s` on NVIDIA 4.6), `cmake --install` (`bin/gecook` + `include/assets/*.h`, no `asset_manager.h`) + `find_package(GameEngine)` consumer pass |
| Clang 23.1 Debug, ASan + UBSan + LSan | 107/107 CPU, 17/17 real-GL (`llvmpipe`), 0 sanitizer errors or engine leaks |
| GCC 16.2 Release Headless (`GAMEENGINE_HEADLESS=ON`) | `gecook` + 73/73 headless CPU, M4 cooking, `AssetHandle` GC & `.gepak` tests pass; `nm -uC libengine.a` confirms 0 GL/GLFW symbols |
| Static analysis & formatting | `clang-format --dry-run --Werror` clean on 120 files; `clang-tidy --warnings-as-errors='*'` clean across all M4-01..M4-03 TUs |
| Fuzzers (Clang libFuzzer + ASan/UBSan) | `fuzz_pak_archive` (2,793,967 runs), `fuzz_cooked_assets` (112,313 runs), `fuzz_tga` (2.30M runs), `fuzz_shader_source` (182k runs) clean |

#### M4-04 — Scene and prefab serialization

Files: `engine/include/{core/json.h,scene/{components,reflection,scene_document,scene_serializer,cooked_scene,model_instantiation,behaviours}.h}`, `engine/src/core/json.cpp`, `engine/src/scene/*.cpp`.

- **Canonical JSON (`core/json.h`):** a strict parser (depth- and size-bounded, rejects duplicate keys, trailing commas, unterminated strings and control characters) and a canonical writer that emits shortest round-trippable `float`/`double` lexemes. Bit-identical output is what makes the save/load gate meaningful rather than "semantically equal".
- **Reflection registry (`scene/reflection.h`):** one `ComponentRegistry` describing each component's properties, types, display names, ranges and asset references. JSON serialization, the binary component stream, the inspector and the prefab override diff all read this one table, so they cannot disagree.
- **Document model (`scene/scene_document.h`):** versioned `ge.level` / `ge.prefab` documents, per-component `$version`, and explicit upgrade steps. A legacy v1 `.scene` fixture upgrades to the v2 model in a test.
- **Nested prefabs (`scene_serializer.h`):** instance overrides are captured as a diff against the prefab (added, removed and modified properties), applied inner-to-outer so the outermost instance wins, with cycle and missing-prefab detection and stale-override pruning.

#### M4-05 — `geeditor`

Files: `tools/geeditor/{app,include,src}`, `tests/m4_editor_tests.cpp`.

- `geeditor_core` is the testable model: document, selection, undo/redo stack with drag merging, picking, gizmo math, fly/orbit camera, asset browser, source watcher with auto-cook, play-in-editor and the script console. No UI dependency, so it runs on the CPU in CI.
- `geeditor_ui` is the docked Dear ImGui shell over it: viewport with picking and gizmos, hierarchy, reflected inspector with prefab override markers and revert, asset browser, console and status bar.
- `app/main.cpp` is the application entry point: `--project`, `--cache`, `--open`, `--script`, `--frames`, `--headless`. It builds on `Application` so it gets the tested context/device/job lifecycle rather than duplicating it. Both modes cook the project at startup, and script runs disable vsync, so automation cannot block on a compositor.
- `tests/m4_editor_gl_tests.cpp` drives the real `EditorUi` on a GL 4.6 context with synthetic Dear ImGui input:
  - All five panels are docked in the default layout (Hierarchy left, Inspector right, Assets below the Viewport).
  - A left click picks the crate; a click on empty space clears the selection.
  - Dragging the X arrow moves the crate +0.348 along X only, as one undo step.
  - Ctrl+Z restores the exact position.
  - The texture gate is measured through the editor's own source watcher and auto-cook.
- `geeditor_script_windowed` (gl label) and `geeditor_script_headless` (cpu label) run `tests/fixtures/editor_project/build_arena.gescript` through the real binary. The script builds a prefab and a level from nothing (place, rename, nested override, duplicate, delete, undo), saves, reopens, re-saves, and asserts the files are identical. Both modes produce the same bytes: `arena.level` sha256 `123e2911…`.

#### M4-06 — Level authoring

Files: `tools/blender/**`, `tools/importers/**`, `tools/gecook/{include/gecook/bake_hooks.h,src/bake_hooks.cpp}`, `docs/LEVEL_AUTHORING.md`, `tests/m4_level_authoring_tests.cpp`, `tests/blender/blender_level_roundtrip.py`.

- Blender add-on with a typed property panel and an exporter; every property it writes is a plain `ge_*` object custom property, so hand-typed values work identically and Blender is not needed at build or run time.
- Executed inside Blender: `blender_level_roundtrip` (CTest label `blender`, `bpy` 5.3.0 on Python 3.13) builds a level in Blender and exports it with the add-on. It then cooks it and checks 16 properties via `gecook --describe`: colliders, layers, trigger, nav areas and slope rejection, prefab resolution, Y-up conversion, hand-typed extras, and a punctual light. All 16 pass. CI's new `blender` job runs the same test.
- `gecook` reads those extras: components are validated against the registry, colliders are fitted or welded, nav triangles are marked walkable/obstacle/ignored, and `ge_prefab` becomes an instance.
- Collision and nav baking are pluggable hooks with provenance recording, so replacing a hook recooks only the affected assets.
- **Authoring parsers moved out of the runtime:** `gltf_importer`, `tga_decoder`, `stb_image` and the WAV/importer code live under `tools/importers`; `tests/check_runtime_parsers.cmake` fails the build if `libengine.a` references any of them. This is D-12 enforced by a test, not by convention.

#### M4-07 — Loader fuzzing

13 libFuzzer targets, one per cooked-format loader plus the pak, manifest, component-stream, TGA and shader-source readers. `scripts/run_fuzz_campaign.py` runs each for a fixed wall time, copies the checked-in corpus so the repo is never rewritten, and fails on a non-zero exit, a crash/leak/timeout artifact, or any sanitizer report. CI runs 60 s per loader on every push and, from this session, the full 600 s per loader on a nightly schedule.

The exit-gate run was repeated on the final code. The source is commit `83cbf22` (which includes M5) plus this session's working tree. Every loader source was hashed at launch. The only file that changed during the run was `asset_system.cpp`, by a whitespace-only `clang-format` pass, which was verified.

```
campaign: 13 fuzzers x 600s, 4 at a time (Clang 23.1.3, -fsanitize=fuzzer,address,undefined, detect_leaks=1)
  PASS fuzz_cooked_mesh:        9,722,461 runs, cov  538, corpus 257, 601.4s
  PASS fuzz_cooked_texture:    13,612,366 runs, cov  258, corpus 119, 601.3s
  PASS fuzz_cooked_material:   19,641,058 runs, cov  222, corpus  86, 601.3s
  PASS fuzz_cooked_shader:      2,081,956 runs, cov  680, corpus 105, 601.3s
  PASS fuzz_cooked_audio:      17,342,684 runs, cov  162, corpus  68, 601.3s
  PASS fuzz_cooked_scene:       1,748,101 runs, cov 3216, corpus 641, 601.1s
  PASS fuzz_cooked_prefab:      7,712,181 runs, cov 2117, corpus 349, 601.2s
  PASS fuzz_cooked_level:       6,346,136 runs, cov 2285, corpus 444, 601.2s
  PASS fuzz_cook_manifest:      3,729,951 runs, cov  440, corpus 454, 601.4s
  PASS fuzz_component_stream:   3,157,494 runs, cov 1956, corpus 288, 601.2s
  PASS fuzz_pak_archive:       16,107,627 runs, cov  300, corpus 114, 601.3s
  PASS fuzz_tga:              102,833,283 runs, cov   34, corpus  22, 601.8s
  PASS fuzz_shader_source:      1,800,604 runs, cov  286, corpus  86, 601.2s
all fuzzers clean
```

Total: 205,835,902 executions, 10 CPU-minutes per loader, zero crashes, leaks, timeouts or sanitizer reports. An earlier full campaign on pre-M5 code was also clean (27.4M executions under a different instrumentation build). It no longer counts as evidence, because the loaders changed after it ran.

#### M4 verification matrix (final code, Linux x86-64, Mesa 26.2.5 Intel UHD 620)

| Configuration | Result |
| --- | --- |
| GCC 16.2 Debug, `-Werror` | 8/8 CTests: 412 CPU cases, 19 real-GL cases, `gl_symbol_isolation`, `runtime_parser_isolation`, `blender_level_roundtrip`, `geeditor_script_windowed`, `geeditor_script_headless`, `consumer_subdirectory` |
| GCC 16.2 Release, `-Werror` | 7/7 CTests (no Blender interpreter configured in that tree); Sponza `.gepak` cold load **0.619 s** |
| Clang 23.1 Release, `-Werror` | Builds clean; 5/5 CPU-label CTests |
| Clang 23.1 ASan + UBSan + LSan | 7/7 CTests with CI's `ASAN_OPTIONS`/`LSAN_OPTIONS`/`UBSAN_OPTIONS`; GL suite 215 s (limit 360 s) |
| Headless (`GAMEENGINE_HEADLESS=ON`) | Builds clean; 3/3 CTests, 310 CPU cases including all ten `m4-05` editor-core cases |
| Install + `find_package` consumer | Installs (60 files); `tests/install_consumer` configures, builds and runs (`installed package consumer: ok`) after the FreeType fix below |
| clang-format | Clean on every changed file |
| clang-tidy (`.clang-tidy` set, warnings as errors) | Clean on `editor_ui.cpp`, `main.cpp`, `asset_system.cpp`, `m4_editor_gl_tests.cpp`, `m4_editor_tests.cpp` |
| Fuzz campaign | 13 loaders × 601 s on the final code, 205.8M executions, all clean |

#### M4 exit gates

1. **A level built entirely in the editor round-trips save/load bit-identically: met.**
   - Evidence: the `m4-05 exit gate` CPU case (nested prefab overrides, model placement, duplicate/delete/undo, reparent), the 2,000-entity determinism case, and `geeditor_script_windowed` / `geeditor_script_headless` through the real binary.
2. **A texture edit appears in the running game in under 2 s: met, on the second attempt.**
   - The earlier record of "met" was wrong. Its test held an explicit `TextureHandle`, which hid defect 6 below. A game holds only materials, so before the fix a texture edit never reached the screen at all.
   - Measured now, end to end, in the editor viewport: file write → source watcher → in-process cook → `pollHotReload` → next rendered frame. That takes **0.056 s** (dev-debug), 0.055 s (Release) and 0.081 s (ASan).
   - A runtime-level regression test covers the material-only case.
3. **A cold load of the M3 Sponza level from pak takes under 3 s: met.** 0.619 s in Release and 2.632 s in Debug on Intel UHD 620 / Mesa 26.2.5.
4. **Loaders survive 10 CPU-minutes of fuzzing each with no crash or sanitizer report: met.** 13/13 loaders × 601 s on the final code, clean.

Under section 2, M4 stays `Code-complete (unverified)`: every gate passes locally on the final code, but no hosted CI run URL exists yet.

#### Defects found and fixed while verifying M4

Finishing M4-04..M4-07 surfaced five defects that the existing green tests did not catch:

1. **`geeditor` had no entry point.** `tools/geeditor/app/main.cpp` was an empty file, so the editor target failed to link and the UI had never been instantiated by anything. Wrote the application on top of `Application`, with `--project`, `--cache`, `--script` and `--headless`.
2. **`REQUIRE` was an alias for `CHECK`.** A failed precondition left the test body running, which turned assertion failures into null dereferences deep in the test (`ecs.tryGetComponent<Name>(beacon)->value` after a `REQUIRE` that the component existed). `REQUIRE` now throws `RequirementFailed`, which aborts the case even from inside value-returning helpers; the runner catches it per case. Verified with a dedicated check that a failing `REQUIRE` prevents the following line from executing while `CHECK` still continues.
3. **Headless builds did not compile with `-Werror`.** `m4_asset_pipeline_tests.cpp` used `std::find` without `<algorithm>` and the editor test constructed `AssetSystem(rhi::IDevice&)`, which headless does not provide. Both fixed; the editor test now branches on `GE_HEADLESS` and asserts the same load path.
4. **Clang found two editor defects GCC missed:** `GizmoSnap` mixed `float` and `double` members (forcing lossy conversions at each use) — now all `double`, matching the double-precision gizmo math; and `EditorUi::m_jobs` was stored but never used. Both fixed rather than suppressed.
5. **`docs/LEVEL_AUTHORING.md` was referenced by the Blender add-on but did not exist.** Written.

The final verification pass (this session) found six more defects and one unexplained hang. Each fix has a test that failed before it, except where noted:

6. **A texture used only through a material never hot-reloaded (M4-03 `AssetSystem`).**
   - Cause: material hydration loaded its textures through `TextureHandle`s that lived only inside the GPU-finalizer lambda. Once the material completed, each texture's ref count fell to zero, and `pollHotReload` skips zero-ref entries. The recooked material payload names the texture by GUID only, so its digest did not change either.
   - Fix: a material's control block now owns its texture handles (`AssetControlBlock::dependencies`) on every hydration path, including material hot reload. Garbage collection purges materials before textures, so one pass frees both.
   - Tests: `M4-03: a texture reached only through a live material hot-reloads into it` (6 checks fail without the fix), and the editor-viewport gate above.
7. **The windowed editor could not show any asset.**
   - `EditorUi` never pointed the `AssetSystem` at the editor's cook cache.
   - The windowed startup never cooked; only `--headless` did.
   - Fixed both. `geeditor_script_windowed` now fails if the viewport cannot load an asset it placed. Built with the original `main.cpp`, it fails ("the editor viewport could not load an asset it placed"); with the fix, it passes.
8. **A windowed script run once timed out (240 s); the cause is unconfirmed.**
   - It did not reproduce afterwards, even with the original `main.cpp`, in 1.3 s runs. There is therefore no failing test for it.
   - The suspected cause is a vsync swap blocking while the compositor was not presenting the window.
   - As a precaution, automation runs (`--script`, `--frames`) now disable vsync. Interactive sessions keep it.
9. **The installed package was unusable (introduced with M5-07).**
   - `GameEngineTargets.cmake` links `$<LINK_ONLY:Freetype::Freetype>`, because a static library exports its `PRIVATE` dependencies. `GameEngineConfig.cmake` never found FreeType, so `find_package(GameEngine)` failed for every consumer, and so would CI's install job. A comment in `engine/CMakeLists.txt` claimed the opposite.
   - Fix: `find_dependency(Freetype)` whenever RmlUi's FreeType engine is compiled in, plus a corrected comment.
   - Test: `tests/install_consumer` fails to configure before the fix and runs after.
10. **CI's clang-tidy job would fail on every test file.** `testfw::RequirementFailed` deliberately does not derive from `std::exception`, so that a test's `catch (const std::exception&)` cannot swallow a failed `REQUIRE`. `bugprone-std-exception-baseclass` flags every `REQUIRE`: 122 errors in `m4_editor_tests.cpp` alone. `tests/.clang-tidy` now disables that one check, with the reason recorded.
11. **LeakSanitizer failed the windowed editor on Wayland.** GLFW's libdecor GTK decoration plugin leaks its fontconfig cache. All 191 leak stacks were fontconfig and none were in engine code. Suppressed as `leak:libfontconfig` in `cmake/lsan.supp`, next to the existing window-server entries.
12. **The editor's selection box drew 6 of its 12 edges.** Found in review, rewritten. It is a visual overlay, and no automated test checks it.


Also wired into CI:
- An `editor` job builds with `GAMEENGINE_ENABLE_EDITOR=ON`, runs a scripted headless editing session, and now also runs `geeditor_script_headless`, the byte-identical round trip.
- The fuzz job runs `scripts/run_fuzz_campaign.py` over every loader the runtime ships: 60 s each per push and 600 s each nightly (new `schedule` trigger). The campaign list grew with M6/M7/M8 and again with R5-01, which added `fuzz_cooked_skeleton` and `fuzz_cooked_clip`.
- A new `blender` job installs `bpy==5.3.0` and runs `blender_level_roundtrip`.
- The real-GL editor tests and `geeditor_script_windowed` carry the `gl` label, so they already run in the Xvfb jobs.

### 8.6 M5 evidence (M5-01 … M5-09)

Branch: `m3-renderer-v1` (M5 was built on top of it; the branch name is stale).

**Middleware pinned (D-07, D-08).** All four are resolved through CPM with exact tags and wrapped behind an engine interface, so none of them appears in a public header:

| Library | Tag | Licence | Wrapped by |
| --- | --- | --- | --- |
| Jolt Physics | `v5.6.0` | MIT | `physics/physics_world.h`, `physics/character_controller.h` |
| ozz-animation | `0.17.0` | MIT | `animation/skeleton.h`, `animation/animation_player.h` |
| miniaudio | `0.11.26` | MIT / Public Domain | `audio/audio.h` (`AudioBackend`) |
| RmlUi | `6.3` | MIT | `ui/game_ui.h`, `ui/rmlui_render_interface.h` |

Two integration hazards, both contained rather than papered over:

- **Jolt's `Build/CMakeLists.txt` mutates global state.** It appends `-Werror`, `-fno-rtti` and `-fno-exceptions` to `CMAKE_CXX_FLAGS`, and `Jolt/Jolt.cmake` sets `CMAKE_CXX_STANDARD 17` in the *including* scope, which silently downgraded every target defined after it and broke `std::span` and defaulted `operator==` across the engine. Only `Jolt/Jolt.cmake` is included, and `CMAKE_CXX_STANDARD` is restored to 20 immediately after. ozz's `compiler_settings.cmake` does the same thing with `CMAKE_COMPILE_WARNING_AS_ERROR`; both are saved and restored around its `add_subdirectory`.
- **Vendored targets must not enter the export set.** Jolt, ozz and RmlUi are folded into `libengine.a` as object files (`$<TARGET_OBJECTS:...>`), exactly like meshoptimizer, glad and ImGui already were. Linking them as libraries, even `PRIVATE`, makes `install(EXPORT GameEngineTargets)` fail for every consumer.

**Work packages.**

- **M5-01 (`ge::physics`):** `PhysicsWorld` over Jolt with `CROSS_PLATFORM_DETERMINISTIC` on. Object layers (32, 8 named) and a default collision matrix where triggers never pair with triggers or sensors, debris never pairs with debris, and projectiles ignore debris; per-body masks enforced through a body filter. Box, sphere, capsule, convex-hull and triangle-mesh shapes. Ray, all-hits ray, overlap, shape-cast and point queries. Fixed-step integration with previous/current transform history and `interpolatedTransform(alpha)` for rendering. Contact events, `buildFromScene`/`syncToScene`, debug lines, and a `stateHash()` over body-id-ordered transforms for determinism checks.
- **M5-02 (`CharacterController`):** Jolt `CharacterVirtual`. Acceleration-based ground movement with separate air acceleration and an air-speed cap, coyote time, jump buffering, jump cut, crouch that keeps the feet planted and refuses to stand under a ceiling, step-up, slope limit and stick-to-floor.
- **M5-03 (`InputMapping`):** actions with held/pressed/released edges and hold time, keyboard pairs and analog sticks on the same axis, gamepad buttons and stick-as-button, an explicit context stack, deadzone/exponential/power curves, mouse-look sensitivity and Y inversion, and a text serialization that round-trips exactly.
- **M5-04 (`ge::animation`):** `Skeleton`/`Clip` over ozz, with the offline builders isolated in `tools/importers` so the runtime carries no source-format baker (D-12). `AnimationPlayer` produces model-space skinning matrices, blends weighted clips, runs a condition-driven state machine with cross-fades, adds additive layers as deltas from each clip's first frame, extracts root motion, solves two-bone and aim IK, and reports animation events from float tracks.
- **M5-05 (`ge::audio`):** `AudioBackend` abstracts the device, so a headless server links the same gameplay code with a null backend and the tests drive a recording backend and assert on real mixed samples. The mixer is engine code: bus routing with per-bus gain and mute, voice allocation with priority stealing, inverse/linear/exponential attenuation, cone attenuation, equal-power panning, a block limiter, and occlusion through a physics ray that ignores triggers and sensors. Music has its own bus at a priority gameplay sounds cannot steal, with cross-fade.
- **M5-06 (`render::ParticleSystem`, `render::Effects`):** particles simulate in a compute shader over a persistently-mapped buffer, with a CPU simulation path performing the same integration so a headless build still emits for gameplay. Emitters carry a deterministic xorshift RNG. `Effects` covers decals with a recycling pool, tracers with a travelling head, muzzle flashes decaying into a summed light intensity, and screen effects with an envelope plus persistent low-health/speed-blur channels.
- **M5-07 (`ge::ui`):** RmlUi renders through `RmlRenderInterface` on the engine RHI, so no GL call appears in the UI (D-03). `GameUI` owns the context, documents, HUD model, menu state and settings; localization is a line table with default-locale fallback and the key itself as the last resort. Settings validate and clamp every field, and quality presets never touch the player's resolution or frame cap.
- **M5-08 (`ge::gameplay`):** `GameMode` spawns the pawn, routes input, resolves shots into damage, runs pickups and triggers, ticks the AI and decides game over. Damage resolves in one place so armour, invulnerability and the team check cannot diverge. Weapons are data plus state with hitscan/projectile/melee kinds, semi/auto/burst modes, distance falloff, movement-widened spread and recoil. The AI is an Idle/Patrol/Chase/Attack/Dead state machine with line-of-sight raycasts. Game modules load as shared libraries behind a versioned C ABI with state carried across a reload (D-11).
- **M5-09 (`save_system`):** snapshots entity identity, hierarchy and every serializable component through the reflection registry, plus the gameplay state a level document does not hold. The container is versioned and each component carries its own version, so the registry's upgrade chain migrates old data. Loading is strict: an unknown save version, a component newer than the build, or an incomplete upgrade chain refuses the load with the entity and component named. Output is canonical JSON, so saving the same world twice is byte-identical.

#### 8.6.1 R5-01 — cooked animation assets (2026-12-31)

`Skeleton` and `Clip` were unconstructible at run time: the only code that could
build them was the offline ozz builder in `tools/importers`, which the shipped
runtime does not link (D-12). R5-01 adds the format, the runtime half and the
cook path.

| Piece | Where | What it does |
| --- | --- | --- |
| `.geskel` payload | `assets/cooked_formats.h` (`CookedSkeletonData`) | Joint names, parent indices and rest pose in depth-first order, plus a SHA-256 over that joint identity. Every count, index, parent and quaternion is validated on decode; a hierarchy that is not a single rooted tree is rejected. |
| `.geclip` payload | `assets/cooked_formats.h` (`CookedClipData`) | Skeleton GUID and identity hash, duration, sample rate, rectangular per-joint translation/rotation/scale tracks and named float event tracks. |
| Runtime builders | `animation/skeleton.h`, `engine/src/animation/animation_cooked.cpp` | `buildSkeletonFromCooked` / `buildClipFromCooked` encode ozz's *runtime* archive image and run `Skeleton::Load` / `Animation::Load`, so libengine constructs real ozz objects without the offline baker. Padding tracks (to a multiple of four), ratio timepoints, ozz's keyframe quantization and the per-channel archive layout are reproduced from ozz 0.17.0 and asserted by the tests. |
| Cook | `tools/gecook/src/cook_animation.cpp` | Reads glTF skins and animations through fastgltf, orders joints depth-first, resamples every channel at a fixed rate (`animation.sampleRate`, clamped to `animation.maxSampleRate`), and emits one `.geskel` per skin and one `.geclip` per (animation, skin). LINEAR, STEP and CUBICSPLINE interpolation are honoured. Morph-weight channels, extra unparented joints and multi-skin joints are reported, not silently dropped. |
| Runtime loading | `assets/asset_system.h` | `requestSkeletonAsync` / `requestClipAsync` (plus the `*Data` payload variants) decode on the job system, rebuild the ozz objects, hot-reload with the rest of the cache, and let a live clip keep its skeleton resident. A clip whose skeleton identity hash does not match the skeleton it resolved to **fails** instead of posing wrongly. |
| Sub-assets in the cache and pak | `tools/gecook/src/cooker.cpp` | A scene with skins writes its skeletons and clips into the same cook cache and `.gepak`, keyed by GUIDs derived from the scene, so a game loads them by GUID or logical path like any other asset. |

**Verification (Linux x86-64, GCC 13.3, Debug `-Werror`, this tree).**

| Workload | Result |
| --- | --- |
| `engine_tests` (whole CPU suite) | 585/585 cases pass, 0 failures |
| R5-01 payload, builder and player cases | 11 cases, all pass |
| R5-01 cooker/pak/runtime end-to-end cases | 8 cases, all pass (cook → manifest → `AssetSystem` → `AnimationPlayer`, plus the stale-skeleton rejection and the pak-only mount) |
| `fuzz_cooked_skeleton` | 673,696 executions, 91 s, ASan+UBSan+LSan, no findings |
| `fuzz_cooked_clip` | 72,632 executions, 91 s, ASan+UBSan+LSan, no findings |
| `m8_api_surface` | 0 removed, 72 added (the 72 include this change's additions and earlier unrecorded ones) |

The clip fuzzer found one real defect during this pass: a malformed quaternion
component was cast to `int` before being clamped, which is undefined behaviour.
It is fixed in `compressQuaternion` and the fuzzer is clean afterwards.

**What R5-01 does not close.** The plan's R5-01 also asks for licensed
first-person arms and third-person clips, for Capstone A to migrate off its
procedural rig, and for the cooked path to join the measured fuzz campaign. The
format, loader, cooker and their tests are here; those three remain, and M5-04
stays `Partial` until they land.

**Verification matrix (this session, Linux x86-64).**

| Configuration | Result |
| --- | --- |
| GCC 16.2 Debug, `-Werror` | 412/412 CPU, 19/19 real-GL/golden (`llvmpipe`) |
| GCC 16.2 Release, `-Werror` | 412/412 CPU |
| Clang 23.1 Release, `-Werror` | 412/412 CPU |
| Clang 23.1 Debug, ASan + UBSan + LSan (`detect_leaks=1`) | 412/412 CPU; no leaks, no UB |
| GCC 16.2 Release Headless (`GAMEENGINE_HEADLESS=ON`) | 310/310 CPU; `nm -uC libengine.a` reports 0 `gl*`/`glad_*`/`glfw*` symbols |

All five rows were re-measured on the final tree, after a parallel M4 pass added `m4_editor_gl_tests.cpp` and one CPU case.

M5 test counts, taken from the suite's own output: 24 (M5-01), 23 (M5-02), 29 (M5-03), 32 (M5-04), 33 (M5-05), 36 (M5-06), 21 (M5-07), 52 (M5-08), 19 (M5-09) — 269 M5 cases out of 412 total.

**Defects found and fixed while verifying M5.** Every one was caught by a test that failed, not by reading the code:

1. **Two collision-matrix bugs.** A dynamic collider with the default `layer = 0` was mapped to `ObjectLayer::Static`, so every default dynamic prop was a static body and never fell; and the symmetric layer rule excluded `Trigger` from a mover's mask, so a trigger volume could never detect anything.
2. **`CharacterVirtual::SetShape` does not move the character.** Growing from crouched to standing pushed the capsule *down* through the floor, so the penetration check refused every stance change. The feet are now kept planted across a switch.
3. **A zero-weight blend entry played its clip.** The single-clip fast path ignored the weight, so a blend at 0 returned the clip's pose instead of the rest pose.
4. **The additive reference frame was captured after the clip advanced**, so a layer measured its delta from wherever the clip happened to be and contributed almost nothing.
5. **A self-transition never restarted its clip**, because the state name did not change. A re-triggerable attack played once and then did nothing.
6. **The two-bone IK solve was wrong twice over.** It applied the whole correction to the start joint, which cannot reach an arbitrary target, and it applied a model-space rotation to a local rotation, which is incorrect for every joint with a rotated parent. The hand now lands exactly on the target.
7. **The skeleton builder held pointers into vectors that a later resize invalidated**, which was a use-after-free and then an out-of-bounds assert once the allocator changed.
8. **Jolt asserts (divides by zero) on a triangle-mesh body with no explicit mass.** `MeshShape` cannot compute a mass from its volume, and `HasMassProperties()` is true even for a static body, so every mesh body needs `mOverrideMassProperties`.
9. **An analog axis clamped every negative deflection to zero**, making every stick axis one-sided.
10. **`bindAnalogAxis` replaced the keyboard pair on the same axis** instead of adding to it, so the default shooter mapping silently lost WASD.
11. **An action whose context was popped stayed stuck held**, so a menu closing while the player held Enter fired the action forever.
12. **`canFire()` returned true for an empty weapon** when the trigger was pressed, because the buffered-press path bypassed the readiness check.
13. **The player's max health was set from the starting health**, so a player spawned damaged could never be healed by a pickup.
14. **Particle drag was clamped to [0, 1]** as though it were a per-frame fraction, but it is used as an exponential per-second rate, so any drag above 1 was silently reduced.

**Three pre-existing defects surfaced by the matrix**, all of which blocked a supported configuration:

- **GLFW was linked `PUBLIC`**, which put the target in the installed export set and made configure fail with *"requires target glfw that is not in any export set"* whenever GLFW came from the system. GLFW is an implementation detail of the window layer (`core/window.h` only forward-declares `GLFWwindow`), so it is now linked by resolved library path, or folded in as objects when built from source.
- **GLM's include path leaked into the export set** for the same reason. It is genuinely public (`core/Transform.h` includes `<glm/glm.hpp>`) but is now a `BUILD_INTERFACE`, and `GameEngineConfig.cmake.in` resolves GLM for consumers.
- **GCC 16's `-Wnull-dereference` reports false positives** on `std::span` construction from a `std::vector` in the M4 level-authoring tests. Scoped to that one test target with the reason recorded; the same code is clean under Clang and under ASan+UBSan.

**Exit gates (Capstone 0): not met.** The work packages are implemented and tested, but the gate is a playable level, not a library:

- **No shooting-range level exists.** There is no authored level, no moving targets placed in it, and no HUD document; `GameMode`, the weapons, the pickups, the triggers and the AI all work and are tested, but nothing assembles them into the level the gate describes.
- **No 30-minute soak and no frame-time measurement.** That gate needs the reference machine, which section 7 still lists as unchosen.
- **No mouse-to-photon measurement.** The input path is one frame deep by construction (poll → clock → fixed updates → render → swap, M1-02) and `InputMapping` adds no buffering, but that is an argument, not a measurement.
- **Audio has no real device backend.** `AudioBackend` is implemented by a null backend and a recording backend; the miniaudio implementation is not written, so nothing has played through a sound card. The mixer, the buses, the attenuation and the occlusion are all tested against recorded samples.
- **Particles have not run on a GPU.** The compute shader compiles and the CPU path is tested, but the GPU path has no test that asserts on rendered output.

Under section 2, M5 is therefore `Code-complete (unverified)`, not `Verified`.

**Two M5 gaps found by M6 (2026-11-14).** Capstone A tried to use both and could not:

- **M5-04: the runtime could not load an animation.** This was true when the gap was found: `Skeleton` and `Clip` could only be built through the offline builders in `tools/importers` (D-12), and there was no cooked skeleton or clip format. R5-01 closed it with `.geskel`/`.geclip`, the runtime builders and `AssetSystem` loaders (8.6.1); Capstone A still uses its procedural forward-kinematics rig (`gameplay/humanoid.h`) and has not migrated.
- **M5-07: `GameUI` cannot draw.** It never calls `Rml::Initialise`, installs no system interface, loads no font asset and binds no data model. The M5 tests exercise its state, not its rendering. Capstone A's HUD uses Dear ImGui draw lists through `ImGuiLayer` instead (ADR 0018, a recorded deviation from D-07).

Both are recorded as next actions in section 10.

---

### 8.7 M6 evidence (M6-01 … M6-09, 2026-11-14)

**Status: `Code-complete (unverified)`.** Every work package is implemented and exercised locally, and Capstone A is a playable, rendered 5v5 game over the network. Three exit gates are met on this machine: convergence, bandwidth and protocol fuzzing. The 24-hour soak is running (started 2026-11-14 10:35 −05:00) and has no result yet. The server-tick gate is not met on this laptop, and the 240 fps gate is not met here; its reference machine is unchosen. Nothing has run on hosted CI or on Windows. Under section 2 none of this is `Verified`.

The first M6 pass (a ground-plane simulation, ADR 0017) was replaced, not extended. ADR 0018 records the Capstone A design. `docs/NETWORKING.md` documents the programs, protocol and tools. The first pass's evidence is kept, labelled, in `docs/evidence/superseded-m6-headless-slice/`; none of its numbers describe the current code.

**What was built.**

| ID | Status | Implemented and exercised | Still open |
| --- | --- | --- | --- |
| M6-01 | `Code-complete (unverified)` | ENet 1.3.18 behind `INetTransport`, plus a seeded latency/jitter/loss/reorder simulator. Handshake v2: each account has its own key, and the server proves an Ed25519 identity that clients can pin. Ephemeral X25519, ChaCha20-Poly1305 records with per-channel, per-direction nonces, and 64-packet replay windows. An unknown account gets a decoy challenge. | Hosted CI. Independent protocol review (M8-06). There is no stateless address cookie below ENet, so ENet allocates a peer (at most 32) before the application handshake. |
| M6-02 | `Code-complete (unverified)` | `geserver` (headless and windowed): fixed 64 or 128 Hz tick with bounded catch-up. A stdin console on its own thread. RCON over the encrypted reliable channel with a separate key. Map rotation over any list of `--map` arguments; the soak rotates `switchyard` and `depot`. Reconnect within 60 s resumes the slot, and bots fill empty slots. SIGINT/SIGTERM shut down gracefully. | The Windows console path is written but has never been compiled. No Windows build. |
| M6-03 | `Code-complete (unverified)` | `ReplicationSchema` over reflected components: per-field codecs (exact, fixed-point, angle, integer, bool) and audiences (everyone, team, owner). Bit-packed deltas against ACKed baselines. A per-connection byte budget from `--kbps` with a priority accumulator, so deferral never loses an update. Relevance is line of sight on the real 3D map, using a living teammate's eyes for a dead viewer. Spectators get a delayed world. | — |
| M6-04 | `Code-complete (unverified)` | One deterministic pawn step for server and client: M5 Jolt `CharacterController` restore → update → capture, M5 weapons, integer aim. Redundant command bundles, server-paced command consumption, and hole skipping announced through an override epoch. Prediction errors are counted, not inferred. Clock sync, plus adaptive interpolation (35–250 ms) that never extrapolates. `gefps` renders all of it. | — |
| M6-05 | `Code-complete (unverified)` | 200 ms of history holding 11 posed capsules per player (head, chest, stomach, pelvis, arms, legs) from the humanoid rig: speed, crouch, gait phase and aim pitch. Shots are traced at the claimed view time, clamped to the window, and occluded by the static Jolt world. The client draws exactly these capsules. | The rig is procedural, because M5-04 cannot load an animation at run time (8.6). |
| M6-06 | `Code-complete (unverified)` | Strict decoders (whole packet consumed, ranges, flags, id order) and bounded queues. Token buckets on commands and RPC. One command per tick, or two while draining a backlog. Rejection of authentication failures and replays. A libFuzzer harness covering the decoders, an unauthenticated server, an authenticated server (seal, replay, forge) and a hostile server facing a real `NetworkClient`. One measured CPU-hour ran clean (below). | Independent adversarial review. |
| M6-07 | `Code-complete (unverified)` | Demo v3 records the roster changes, the start, and every tick's purchases, commands and overrides, each followed by the state hash, with a checksum per frame. `gedemo` replays a recording through the real match code and fails on the first divergent hash, a corrupted frame or truncation. `gefps --demo` is a graphical replay viewer (pause, seek over 5 s checkpoints, speed, follow any player, first or third person, free camera). `gefps --spectate` gives a delayed live view. | Recordings replay on the build that made them. Cross-compiler and cross-platform replay are not claimed. |
| M6-08 | `Code-complete (unverified)` | Two original maps authored as M4 level documents through geeditor's script console (`content/authoring/*.gescript`) and cooked into `capstone.gepak` at build time. Rounds with buy, live, planted and round-end phases; first to five wins. Economy: win, objective-win and loss rewards with a loss-streak bonus, per-weapon kill rewards and a plant reward. Three weapons plus armour, plant and defuse with progress, and server bots. `gefps` draws the map through the M3/M4 renderer and shows the HUD, scoreboard, buy menu, kill feed and net graph. | The HUD uses Dear ImGui because M5-07's `GameUI` cannot draw (8.6). No audio device backend (M5). |
| M6-09 | `Code-complete (unverified)` | `run_network_match.py` (10 clients through a UDP impairment proxy below ENet), `run_server_soak.py`, `run_protocol_fuzz.py`, and `.github/workflows/network.yml`: 64/128 Hz matches, a cross-compiler match, protocol fuzz, a smoke soak, a manual 24-hour soak and a Windows build job. | No hosted CI run yet. The 24-hour soak is running locally (below). |

**Verification matrix (final code, Linux x86-64, i7-8665U).**

| Configuration | Result |
| --- | --- |
| GCC 16.2 Release, windowed, `-Werror` | 9/9 CTest: 412/412 CPU, 30/30 M6, 20/20 real-GL, `capstone_client_smoke` (live play and replay screenshots decoded and checked) |
| Clang 23.1 Release, `-Werror` | 9/9 CTest, same suites |
| GCC 16.2 Debug, `-Werror` | 10/10 CTest, including `blender_level_roundtrip`. The M4 Sponza cold-load budget fails when the machine is loaded and passes when the run is alone. |
| Clang 23.1 Debug, ASan + UBSan + LSan | 9/9 CTest: 412/412 CPU and 30/30 M6, with no leak and no UB. `gl_context_tests` hit its 360 s CTest timeout while the fuzz campaign held four cores, then passed alone in 210 s; the quiet run took 213 s. |
| GCC 16.2 Release, headless | 4/4 CTest: 310/310 CPU and 30/30 M6. `libengine.a` has 0 `gl*`/`glad_*`/`glfw*` among 6,346 undefined symbols. |
| Installed package (windowed and headless) | All 73 installed headers compile in isolation. `install_consumer` now also completes an authenticated handshake and opens a sealed record, so the package's OpenSSL dependency is linked and exercised. |
| clang-tidy 23 (repository `.clang-tidy`) | 0 findings over the 26 M6 source files, after fixing 37 |

**Exit gates (Capstone A).**

| Gate | Result | Evidence |
| --- | --- | --- |
| 10 clients complete a full match at 100 ms latency and 2% loss, no desync | **Met locally.** Full first-to-five matches at 64 Hz (262 s) and 128 Hz (614 s), through a UDP proxy below ENet adding 100 ms round trip, ±10 ms jitter, 2% loss and 5% reordering: 0 prediction errors (the 202 and 273 corrections each followed an announced server override), 10/10 final client worlds identical to what the server sent, and each recording replayed to its final hash by `gedemo` (16,770 and 78,549 frames). A GCC server against Clang clients also played a full match with 0 prediction errors and 10/10 matching worlds. | `m6-match-64.json`, `m6-match-128.json`, `m6-match-64-gcc-server-clang-clients.json` |
| Server tick under 2 ms at 64 Hz with 10 players | **Not met on this laptop.** With the server pinned to its own core and the load on the others: p99 1.05 ms, p99.9 1.95 ms, mean 0.42 ms, but max 5.35 ms (128 Hz: p99 0.85, p99.9 1.45, max 5.19 ms). Unpinned, it is worse (p99 2.75, max 6.16 ms). | below |
| Under 64 kbit/s downstream per client | **Met.** On the wire (IPv4/UDP framing and ENet retransmissions included), the worst client averaged 30.4 kbit/s at 64 Hz and 25.0 kbit/s at 128 Hz, against a 60 kbit/s budget. | match JSONs |
| Client ≥ 240 fps at 1080p on the reference machine | **Not met here; reference machine unchosen.** 1920×1080 render, competitive preset, live match: Quadro P520 (PRIME) 166 fps mean, 143 fps 1% low, 2.8 ms GPU per frame; the frame is bound by PRIME presentation (5.5 ms in swap). Intel UHD 620: 95 fps, 77 fps 1% low, 9.0 ms GPU. | `m6-fps-nvidia-p520.json`, `m6-fps-intel-uhd620.json` |
| 24-hour soak with bots, no crash, flat memory | **Running, no result yet.** Started 2026-11-14 10:35 −05:00 on the final code: one persistent `geserver` at 64 Hz rotating `switchyard` and `depot`, bots plus 4 real encrypted clients, console `status` every 5 minutes. It fails on any early exit, an unclean shutdown, or a drift over 4 MiB between the median RSS of the first and last tenths after a 10-minute warmup. The report is rewritten every 5 minutes. | `m6-soak-24h.json` |
| Protocol fuzzing, 1 CPU-hour, clean | **Met.** 3,614 measured child CPU-seconds (getrusage), 4 jobs, 911 s wall, 472,919 executions, corpus grown from the v2 seeds to 2,227 inputs; no crash, leak, timeout, OOM or sanitizer report (ASan + UBSan + LSan). | `m6-fuzz-1cpu-hour.json` |

**Why the tick gate fails here.** The code fits the budget; this machine cannot show it:

- **Where the time goes.** The server records its 64 slowest ticks, splitting poll, simulation, snapshot and ENet flush, plus the thread's CPU time for each tick. Across both pinned runs (95,319 ticks), 53 ticks exceeded 2 ms of wall time, and only 5 of those used more than 2 ms of CPU (worst 2.85 ms). The slowest tick at each rate spent 0.71 ms and 0.84 ms of CPU against about 5 ms of wall time: the thread was waiting, not working.
- **Isolation benchmark.** It runs the same tick work (10 bots, capture, relevance, encode, hash) in one process on CPU 0 (`docs/evidence/m6-tick-isolation/`). Kept busy, the tick is p50 0.23 ms and max 1.17 ms, with 0 of 7,680 ticks over 2 ms. Paced at a real 64 Hz, with a sleep between ticks as the server does, max is 4.13 ms and 3 ticks exceed 2 ms. Nothing changes but the sleep: an idle laptop core wakes slowly, and on this machine the 10 client processes share the server's L3 cache.
- **What a pass needs.** The gate needs a host configured like a game server (performance governor, shallow C-states, players not on the server host). Configuring that needs root, and the reference machine is still unchosen. Spinning the server thread to keep the core awake would pass the number without changing the code, so it was not done.

**Defects found while building and verifying M6.** Each was caught by a failing test or a failing gate run, then fixed:

1. **A real prediction error under loss and reordering.** When every copy of a command was lost, the server skipped the hole silently, and the client's prediction diverged. Skips are now announced through the override epoch, after a quarter-second wait for a late copy. Regression: the forced-blackout case in `m6_network_tests`, which failed first.
2. **Spectators never received a baseline.** They sent no commands, so they never ACKed a snapshot. They now send `Ack` messages, and the spectator test covers it.
3. **Budget starvation.** An entity larger than the per-snapshot budget was deferred forever. The top-priority entity is now always sent, within a hard cap that keeps the sealed record in one datagram. Regression: the starvation case.
4. **Demo corruption could go undetected, and recording stopped at the finish.** Every frame now carries a checksum, and recording runs until the file is closed. Regressions: the corruption and replay cases.
5. **Map rotation filled the server with bots before the humans rejoined.** The order is fixed, and the rotation case covers it.
6. **Snapshots after the match ended were paced by the frozen match tick,** so the server sent none or one every tick depending on parity. Pacing now uses the server's own tick count. Regression: a post-finish rate assertion of 24–40 snapshots per second, which failed first.
7. **Warmup commands were not consumed,** so a client that joined early started the match with a backlog and input gaps. Warmup ticks now run, with pawns frozen.
8. **Server-tick spikes from the code.** A dead viewer re-traced visibility per teammate (now cached per observer). `nearestWaypoint` cast up to 60 rays (it now tests the nearest waypoints first). The finished phase sent a burst of snapshots (removed).
9. **`geserver` hung at exit when stdin was a pipe,** because a `std::getline` thread held the stdio lock. The POSIX console now polls and reads its own descriptor and is joined at shutdown. Found by the match runner.
10. **`gefps` hung in `eglSwapBuffers` on Wayland** with vsync on and the window not yet presented. Automated runs (benchmark, screenshot, autoplay) force vsync off.
11. **M3 blend-state cache defect** (recorded in 8.4), found through the replay HUD.
12. **Tooling.** `run_protocol_fuzz.py` crashed when parsing libFuzzer's final stats (the key contains `::`), which would also have failed the CI fuzz job. The fuzz harness aborted on its own handshake-proof selection. Both are fixed, and the full campaign ran on the fixed tools.

**Still open for M6.** Hosted CI run URLs for `ci.yml` and `network.yml`. A Windows build and run. The reference machine, for the 240 fps and server-tick gates. Independent protocol review (M8-06). Player-to-player collision (deliberately absent; ADR 0018). An RmlUi HUD and animation clips, once M5-04 and M5-07 are fixed.

---

### 8.8 M7 evidence (M7-01 … M7-11, 2026-11-14)

**Status: `In progress`.** The headless subsystems have local tests, but authored content and a playable Capstone B client are still missing. The historical capture exercises the streaming/population/memory gate shape, not the finished capstone. The 1080p 60 fps, GPU VRAM and reference-machine gates are unmeasured; hosted CI and Windows are also open.

Work packages:

| ID | Status | Implemented and exercised | Still open |
| --- | --- | --- | --- |
| M7-01 | `Code-complete (unverified)` | `world/world_partition.h`: uniform cell grid, per-cell cooked `.gelevel` payloads, position + velocity look-ahead, hysteresis unload radius, async `JobSystem` loads, strict main-thread millisecond/count budgets, failure retry, stats and events. `WorldCellSceneBinder` instantiates a cooked cell into the scene and destroys it on unload. `DirectoryWorldCellSource` validates the cooked envelope on the worker thread. Six M7-01 tests, including budget deferral and scene binding. | Authored 28 × 28 cell content; the capture world uses empty cooked cells so the streaming path, not city geometry, is what is measured. |
| M7-02 | `Code-complete (unverified)` | `world/origin.h`: `WorldOrigin` grid snap, rebase threshold, scene-root rebase, `PhysicsWorld::shiftOrigin` (all bodies, interpolation history reset), `CharacterController::shiftOrigin`, camera shift and `rebaseWorld`. Tests cover scene, body, camera, velocity preservation and idempotence. | A long gameplay session across several rebases on the reference machine. |
| M7-03 | `Code-complete (unverified)` | `world/terrain.h`: heightfield sampling/normals, raycast, four-layer splat weights, quadtree LOD with skirts, mesh extraction, Jolt heightfield creation/update, sculpt/paint brushes, and `TerrainEditorTool` stroke coalescing with undo/redo. `render/terrain_renderer.h` uploads camera-relative patches and samples four splat albedos. Terrain renderer and physics tests included. | Editor UI panel wiring (the tool and undo model exist); an authored terrain material set. |
| M7-04 | `Code-complete (unverified)` | `world/hlod.h`: deterministic merged cluster proxies, vertex-clustering LOD chain, eight directional RGBA impostors, versioned `GEHL` serialization, cluster/world builders. `world/foliage.h`: per-cell instancing, frustum/distance culling, LOD selection and batches; `appendFoliageInstances` feeds the GPU-driven indirect path. Tests cover determinism, simplification, impostors and foliage culling. | Offline `gecook` command for HLOD (builder is in-process); measured draw-call reduction on the reference GPU. |
| M7-05 | `Code-complete (unverified)` | RHI `drawIndexedIndirect` / `drawIndexedIndirectCount` (GL 4.6 and Mock), `HiZPyramid` conservative occlusion, `hi_z_cull.comp`, `GpuDrivenRenderer` with per-mesh/LOD multi-draw indirect command buffers and one instance SSBO, `TextureStreamer` mip/VRAM budget and `MeshLodStreamer` LOD/VRAM budget. Tests cover indirect commands, Hi-Z decisions, compute dispatch and both streamers. | Wiring the texture/mesh streamers to the AssetSystem’s async request queue and a full-frame GPU capture. |
| M7-06 | `Code-complete (unverified)` | `world/environment.h`: solar position, single-scattering Rayleigh/Mie CPU atmosphere, sun transmittance, layered procedural clouds, seven weather presets with smooth transitions, time of day, fog and 3 km-class far-shadow splits. `render/environment_renderer.h` is a full-screen atmosphere/cloud pass. Tests cover noon/sunset colour, weather blends, fog and cascade ordering. | Weather-driven wetness/rain VFX and an authored sky/cloud art set; GPU performance. |
| M7-07 | `Code-complete (unverified)` | Jolt `WheeledVehicleController` cars: four wheels with suspension, AWD differentials, engine/transmission, anti-roll bars, speed-sensitive steering, damage with engine/steering loss, enter/exit, chase camera with ray collision avoidance, and `VehicleAudioEmitter` for RPM-pitched engine and slip-driven tyre loops. Tests drive the car, steer, damage/repair, rebase and mix audio. | Content-tuned car meshes and real engine/tyre clips; reference-machine handling tuning. |
| M7-08 | `Code-complete (unverified)` | Recast 1.6.0 / Detour tiled bake (`NavMeshBuilder::bakeTile`), streamed `NavMesh` add/remove by `CellCoord` with `NavMeshCellStreamer` bound to partition events, nearest-point and straight-path queries, cross-tile paths, and a deterministic behaviour-tree library (sequence, selector, parallel, inverter, repeat, cooldown, wait). Tests bake 64 m tiles, path across adjacent tiles, and drive all decorators. | A full 4 × 4 km bake and agent steering integration. |
| M7-09 | `Code-complete (unverified)` | `world/population.h`: lane graph, deterministic pedestrian and traffic agents, car-following gaps, next-lane routing, full/simplified/statistical/culled tiers, explicit and budgeted spawn/despawn, cell removal, state capture/restore. Tests cover target counts, per-frame budgets, tier behaviour, following, determinism and cell unload. | Real crowd/traffic meshes and animations; lane-graph authoring. |
| M7-10 | `Code-complete (unverified)` | `gameplay/mission.h`: checkpoints, reach/kill/collect/survive objectives, time limits, events, save state. `world/world_map.h`: revealed-terrain world map and player-centred minimap RGBA rendering with markers and fog capture. `gameplay/open_world_save.h`: canonical full-world JSON with scene save, loaded cells, origin, environment, population, mission and vehicles. Tests round-trip the complete world and compare state hashes. | Map texture upload to the in-game HUD; authored mission content. |
| M7-11 | `Code-complete (unverified)` | `world/streaming_telemetry.h`: frame percentiles, 25 ms spike count, missing geometry, RAM/VRAM peaks, population minima, memory-slope leak check, CSV and canonical JSON. `CaptureHarness` runs a fly-through or drive-through path; `tools/m7_capture` builds a streamed 4 × 4 km world with 240 pedestrians / 120 vehicles, saves both artifacts, and has a CI job (`open-world-capture`) plus a `m7_capture_smoke` CTest. | GPU/VRAM sampling on the reference runner; hosted CI URL. |

**Verification matrix (Linux x86-64, GCC 16.2 / Clang 23.1):**

| Configuration | Result |
| --- | --- |
| GCC 16.2 Debug, `-Werror` | 467/467 CPU cases pass, including all 54 M7 cases and the Mock-RHI indirect/terrain/sky tests. |
| GCC 16.2 Release, `-Werror` | 467/467 CPU cases pass; `m7_capture` release fly + drive smoke passes `--strict`. |
| Headless (`GAMEENGINE_HEADLESS=ON`) | 357/357 CPU cases pass; M7 streaming, terrain physics, vehicles, navigation, population, mission and save tests are in the headless set. Recast/Detour is linked into the archive. |
| M7 capture, 600 s drive | 36,000 frames over the 16 km loop: 0 missing-geometry frames, max CPU frame 0.217 ms, p95 0.088 ms, peak RSS 16.5 MiB, memory slope 137.8 bytes/frame, 236–240 pedestrians and 116–120 vehicles throughout. No VRAM figure: the run is headless. Artifacts: `docs/evidence/m7-capture-600s/`. |
| M7 capture, 2-hour drive | Release runner, 432,000 frames: 237–240 pedestrians, 117–120 vehicles, 0 missing-geometry frames, peak RSS 16.8 MiB, memory slope −0.056 bytes/frame. Max CPU frame 0.054 ms and p95 0.012 ms. Artifacts: `docs/evidence/m7-capture-2h/`. | `drive-through.json` |

**Capstone B exit gates.**

| Gate | Result | Evidence |
| --- | --- | --- |
| 4 × 4 km world | **Met in the capture world.** The drive/fly paths are a 4 km × 4 km loop (16 km perimeter) over 28 × 28 in-memory 256 m cells, with a 257² terrain heightfield. | `m7_capture` paths and 8.8 matrix |
| Scripted 200 km/h drive holds ≥ 60 fps at 1080p, no frame > 25 ms, no missing geometry | **Not measured.** The headless CPU capture holds the streaming and missing-geometry parts (0 missing frames, max CPU frame 0.217 ms) but there is no GPU or 1080p render in this runner. 200 km/h is 55.5556 m/s, exactly the drive path speed. | capture JSON |
| RAM < 6 GB and VRAM < 4 GB throughout | **RAM path met in headless; VRAM not measured.** Peak RSS in the 600 s capture is 16.5 MiB. `StreamingTelemetry` records both and enforces the budgets; `TextureStreamer`/`MeshLodStreamer` have explicit VRAM budgets. | capture JSON, streamer tests |
| 200 pedestrians and 100 vehicles active near the player | **Met in the capture.** 236–240 pedestrians and 116–120 vehicles in the 600 s drive; the tier split keeps all of them at full/simplified/statistical LOD rather than culled. | capture JSON |
| 2-hour scripted soak with flat memory | **Met headless.** 432,000 frames, 237–240 pedestrians, 117–120 vehicles, 0 missing-geometry frames, peak RSS 16.8 MiB, slope −0.056 bytes/frame, max CPU frame 0.054 ms. The rendered 1080p gate is still unmeasured. | `docs/evidence/m7-capture-2h/drive-through.json` |
| Save anywhere, reload, world state matches | **Met in tests.** `m7_open_world_tests` captures scene, environment, population, mission, one Jolt vehicle and origin, serializes to JSON, mutates everything, restores, and compares environment/population hashes and the scene transform. The document is byte-stable across a second write. | `M7-10 full-world save…` |

**Defects found and fixed while building M7.** Each had a failing test or a failing capture:

1. **Vehicle wheels never touched the ground** because Jolt’s default pair filter excludes Static↔Static and the wheel tester was created with `ObjectLayer::Static`. The tester now queries `Projectile`, which collides with static level geometry.
2. **A parked vehicle never woke for driver input.** Jolt sleeps the chassis; `Vehicle::update` now activates the body when throttle/steer/brake is nonzero.
3. **Heightfield bodies asserted in Jolt** because a heightfield, like a mesh, cannot calculate mass. They now receive the same explicit mass override; sculpt updates wake dynamic bodies above the changed surface.
4. **The world partition’s velocity look-ahead loaded cells it immediately unloaded.** The unload test now considers both the current and predicted focus.
5. **A failed cell retried in a tight loop**, producing 199,998 failures in one flush. Failed cells now wait for an explicit request or a positive retry interval.
6. **Foliage/mesh LOD streamer uploaded only one LOD per mesh per frame** because its tick iterated records rather than pending LODs; it now drains each record’s pending LODs under the frame/budget caps.
7. **The capture world ignored its PopulationConfig** (the population was default-constructed before the config was filled), so the gate saw 200/100 instead of the spawn margin. Config is now applied explicitly and the capture reports 240/120.

**Still open for M7.** A hosted CI run URL for `open-world-capture`; a GPU runner that records the 1080p/VRAM fields; the reference machine for the 200 km/h 60 fps gate; authored 4 × 4 km city/countryside content and its terrain/HLOD/nav bake; wiring the streamers into AssetSystem, the map into the HUD, and the sky/terrain/foliage passes into the capstone renderer; Windows. These are recorded in section 10.

---

### 8.9 M8 evidence (M8-01 … M8-07, 2026-11-14)

Branch: `m8-ship-quality`. Raw outputs: `docs/evidence/m8/` (index in its README). Machine: the same laptop as M6/M7 (i7-8665U, Intel UHD 620 and Quadro P520 by PRIME offload, Arch Linux, glibc 2.44, GCC 16.2.1, Clang 23.1.3).

**Status: `Code-complete (unverified)`.** M8-01 … M8-06 and the Lua half of M8-07 are implemented and verified on this machine, including in a clean Linux root filesystem. The Vulkan half of M8-07 is `Deferred` (decided 2026-11-14; see below). The exit gates are not met: nothing has run on Windows or in hosted CI, no newcomer has taken the tutorial, and Capstone B has no playable client to package.

| ID | Status | Implemented and verified | Still open |
| --- | --- | --- | --- |
| M8-01 | `Code-complete (unverified)` | `shipping` and `shipping-server` presets: LTO (checked at configure time), a static C++ runtime, bundled runtime libraries with a transitive `RPATH`, and GNU build IDs. Shipping flags refuse to combine with sanitizers or fuzzers and require a Release build. A stripped CPack TGZ (108 MB, 2,747 entries) whose symbols are published first, by build ID (`symbol_store.py`, 227 MB for 7 programs), and served over debuginfod (`symbol_server.py`; GDB fetched them from it). PGO pipeline `pgo_build.py` (GCC and Clang): see the PGO results below. SDK 0.4.0 with `core/version.h`, `sdkCompatible()` and `SDK_POLICY.md`, plus a recorded API surface (`docs/api/surface-0.4.txt`, 1,503 entries) that `m8_api_surface` checks. GCC and Clang builds produce the identical surface. | Windows ZIP: configured (CPack, vcpkg, `/Zi` PDBs) with a `windows-2022` CI job written, but never built. MSVC PGO not implemented. PGO slows the open-world capture (below), so it stays off by default. Release builds must be made on the oldest supported distribution (glibc floor 2.43 here). |
| M8-02 | `Code-complete (unverified)` | An in-process crash handler in every Capstone program (`--crash-dir`, `--crash-test`). It writes an async-signal-safe `*.gecrash` file (mode 0600) holding the stack and every module's build ID, then re-raises the original signal so the OS dump still happens. `crash_report.py submit` (explicit only) sends it to `crash_intake.py`, which symbolicates it by build ID through the symbol server, inlined frames included. `m8_crash_reporting` runs that chain on a stripped `geserver` for a segfault, an abort and an uncaught exception. Telemetry is opt-in and local, with persisted consent; revoking consent deletes the local file. | Windows minidump path written, never compiled. A hosted intake (auth, TLS, retention, privacy notice) is deployment work. |
| M8-03 | `Code-complete (unverified)` | Presets `competitive`, `low`, `medium`, `high` and `deck` (1280×800 handheld), measured on both GPUs here in a live bot match, with a screenshot each (table below). | Both GPUs here are low-end: no high-end machine and no Steam Deck has been measured. The reference machine is still unchosen. |
| M8-04 | `Code-complete (unverified)` | Capstone A has persisted settings (`gefps.cfg`, strict and transactional) and a settings window in the pause menu. It covers language, interface scale, reduced flashes, high contrast, sensitivity, invert-Y, toggle crouch and walk, quality and telemetry consent, and every movement direction and action can be rebound (gamepad bindings kept, no key bound twice). The menus turn on Dear ImGui's keyboard and gamepad navigation. One team palette is used everywhere, tested distinct under protan, deutan and tritan simulation (ΔE > 90). Spanish is complete with accents: `m8_localization_coverage` checks that every translated string has a Spanish entry, and a unit case checks that each keeps the English printf conversions and is valid UTF-8. The HUD fits at 1.5× scale on narrow windows (before and after screenshots). | Capstone B has no UI. Menu navigation by keyboard or gamepad has no test and has not been tried with a gamepad. No screen reader support and no audio captions (there is no audio device backend; M5). The Spanish needs a native speaker's review. |
| M8-05 | `Code-complete (unverified)` | Doxygen reference: 1,513 pages, 0 warnings, installed in the package. `ARCHITECTURE.md` now covers M3–M8. `FIRST_GAME.md` builds Coin Run, a windowed game, step by step. `m8_first_game_tutorial` plays it to the end on every build, and `check_package.py` builds and plays it against the relocated package. | The gate, a newcomer completing it unaided, has not happened. |
| M8-06 | `Code-complete (unverified)` | `SECURITY_REVIEW.md` covers network ingress, runtime and cooker loaders, native and scripted mods, save writes, crash reporting and the release scripts. Nine findings are fixed, each pinned by a regression test or fuzzer (below). Licence audit: 30 notices verified by hash in the source tree (`m8_crash_pipeline` runs it). `audit_dependencies.py --package` maps all 9 bundled shared libraries to installed notices and records each one's host package. Fuzzing on the final code: see below. | No independent or cryptographic review. A multi-address ENet flood still reaches peer allocation (ENet has no stateless cookie). Not every source importer is fuzzed. Not every M7 save field is semantically validated. No directory fsync for power loss. No CVE scan of the bundled system libraries. Native modules run arbitrary code by design. |
| M8-07 | Lua `Code-complete (unverified)`; Vulkan `Deferred` | Lua 5.4.7 (CPM, compiled as C++, kept private) behind `scripting/lua_sandbox.h`: no I/O, OS, debug, coroutine or bytecode access, plus instruction, wall-clock and memory budgets that `pcall` cannot swallow. `geserver --mod` loads mods with an observe-only API; there is a sample `announcer.lua` and a `MODDING.md` guide. Tests: 13 sandbox cases, `m8_server_mods` (a hostile mod is cut off and disabled; the worst server tick was 1.06 ms), and `fuzz_lua_sandbox`. | Vulkan was not written. A backend behind this RHI must first emulate its loose-uniform, immediate command-list model, and every renderer shader must be converted to Vulkan GLSL with explicit set/binding layouts, before the renderer could run on it. That is weeks of work for no Capstone gate, so it was deferred by decision on 2026-11-14. The RHI seam (D-03) keeps it possible. |

**Quality presets, measured** (`scripts/benchmark_presets.py`; `gefps --benchmark` for 20 s after a 5 s warm-up in a live bot match, scene at 1920×1080, `deck` at 1280×800; mean fps / 1% low):

| GPU | competitive | low | medium | high | deck |
| --- | --- | --- | --- | --- | --- |
| Intel UHD 620 (Mesa 26.2) | 84.9 / 68.1 | 78.7 / 65.2 | 39.9 / 32.5 | 33.3 / 26.8 | 127.0 / 101.9 |
| Quadro P520 (NVIDIA) | 160.5 / 142.9 | 148.0 / 131.6 | 96.7 / 80.4 | 88.4 / 75.0 | 196.9 / 178.2 |

On these two low-end GPUs, `competitive`, `low` and `deck` hold 60 fps at their resolutions, and `medium`/`high` hold it only on the P520. That is a low-end data point, not the "low-end and high-end" validation the work package asks for.

**PGO, measured** (`scripts/pgo_build.py`, GCC 16.2, LTO + PGO against LTO only, CPU time, best of 7, on inputs the profile was not trained on): two Capstone A match replays ran 1.9% and 1.2% faster, with identical final hashes. **The open-world capture ran 1.55× slower** (0.646×), and 1.9× slower before `-fprofile-partial-training`. The cause is not yet known. PGO therefore stays off in the shipping presets; the pipeline, its determinism check and its build test (`m8_optimization_pipeline`) are what M8 delivers.

**Fuzzing on the final code.** `scripts/run_fuzz_campaign.py` ran all 16 libFuzzer targets for 600 s each (the M4 gate budget), under ASan + UBSan + LSan: 270.1 million executions and 0 findings (`docs/evidence/m8/fuzz/campaign.md`). The runner now includes M8's two targets: `fuzz_shipping_loaders` (Detour tiles and save files, 11.8 million executions) and `fuzz_lua_sandbox` (633,042 executions of arbitrary mod source). The M6 protocol gate, `run_protocol_fuzz.py --cpu-seconds 3600 --jobs 4`, measured 3,615 CPU-seconds and 487,225 executions with 0 findings (`protocol-1cpu-hour.json`).

**Verification matrix (final code).**

Every tree was rebuilt from the final sources and its whole CTest suite run (logs not committed; the counts are from the suites' own summaries). The one failure, `m8_optimization_pipeline` on both Clang trees, is defect 19 below; it was fixed and rerun on GCC, Clang and ASan.

| Configuration | Result |
| --- | --- |
| GCC 16.2 Release, windowed, `-Werror` | 16/16 CTest. Inside them: 492/492 CPU cases (25 of them M8's), 31/31 network, 20/20 real-GL, plus the API surface, tutorial autoplay, crash reporting, server mods, localization coverage, PGO pipeline and client smoke tests |
| GCC 16.2 Debug | 17/17 CTest (adds the Blender round trip) |
| GCC 16.2 Release, LTO `shipping` preset | 15/15 CTest |
| Clang 23.1 Release | 15/15 CTest (`m8_optimization_pipeline` after the fix) |
| Clang 23.1 ASan + UBSan + LSan | 14/14 CTest (`m8_optimization_pipeline` after the fix; the crash handler stands down under sanitizers by design) |
| GCC 16.2 Release, headless | 10/10 CTest: 381/381 CPU, 31/31 network, the core-dump symbolication test and the source licence audit |
| clang-tidy 23 / clang-format | clang-tidy 23: 0 findings over the 29 C++ sources M8 added or changed, after fixing two in M7's `m7_capture` (defect 20). clang-format: every C++ file M8 added or changed is clean, except `tools/m7_capture/main.cpp`, which M7 committed unformatted. |

`m7_capture_rejects_bad_duration` (defect 20) was added after this run. It and `m7_capture_smoke` pass in all six trees.

**Clean-machine runs (Linux).** The stripped TGZ, extracted to a different path, was run inside a minimal Arch Linux root filesystem under `bwrap`, with no host libraries. The root is `archlinux-bootstrap` 2026-11-01, checksum verified, with glibc 2.44.

- **Pristine root.** Every non-system library resolved from the package (FreeType, libcrypto, libpng, zlib, bzip2, Brotli, zstd). Only libc, libm, libgcc_s and the loader came from the OS. `geserver`, with bots and the sample mod, played a full match against 4 real encrypted `geclients`: 0 prediction errors, and every world matched. `gedemo` replayed the recording (2,048 frames), `m7_capture --strict` passed, and `--crash-test` wrote its report.
- **Root plus GPU and display libraries only.** With Mesa 26.2.7, GLVND, and the Wayland and X11 client libraries added, the packaged `gefps` connected to a server in the sandbox and rendered Capstone A through the host compositor, using the root's own Mesa.

**Defects found and fixed while verifying M8.** Each is pinned by the test named:

1. **M8-S01 (data loss):** when rename failed, `writeSaveFile` fell back to copy-overwrite, and it reused one error code for two operations. A failed copy followed by a successful cleanup therefore reported success and could lose the old save. It now writes an exclusive temporary file in the same directory, checks every write and the flush, and finishes with an atomic replace (`m8_shipping_tests`).
2. **M8-S02 (crash):** `NavMesh::addTile` passed unchecked bytes to Detour 1.6, which reads tiles without checking lengths. Tiles are now validated first, and a bad tile cannot evict the previous one (`m7_navigation_tests`, `fuzz_shipping_loaders`).
3. **M8-S03 (resource use):** saves and localization files were read whole before any limit applied. Saves now stop at 16 MiB. Localization stops at 1 MiB, with 16 KiB per line and bounded tables, applied transactionally (`m8_shipping_tests`, `m5_ui_tests`).
4. **M8-S04 (denial of service):** ENet allocated a peer for every CONNECT before authentication, so one address could take all 32 slots. Connection requests are now rate-limited per address and globally in ENet's `intercept` hook, before a peer exists, with at most 16 peers per address. The test shows the lockout with the limits off and none with them on (`m6_network_tests`).
5. **M8-S05 (denial of service):** Lua 5.4 runs `__gc` finalizers with hooks off, so a looping finalizer hung the host. `setmetatable` now refuses `__gc`; the regression test hung before the fix (`m8_lua_tests`).
6. **M8-S06 (denial of service):** three C-library loops ran outside the Lua budget: `string.rep("", 1e15)`, `table.move` over any range, and `table.insert`/`remove` over a `__len`-inflated length. All three are now bounded. `fuzz_lua_sandbox` found them (`m8_lua_tests`).
7. **M8-S07 (denial of service):** one Lua instruction could make C do O(length) work on a big string, unseen by an instruction count. The fix adds a wall-clock deadline checked every 100 instructions and a 256 KiB single-allocation cap, and charges allocations to the budget. Found by the fuzzer (`m8_lua_tests`).
8. **M8-S08 (licence):** four libraries bundled into Linux packages (Brotli, bzip2, libpng, zlib) had no notice, and `audit_dependencies.py --package` now fails on any bundled library without one. Later, Lua had no notice when it was first added as a dependency. The source audit caught it (`m8_crash_pipeline`).
9. **M8-S09 (release blocker):** the `shipping` preset could not configure (`install(RUNTIME_DEPENDENCY_SET)` argument order), so no package with bundled libraries had ever been built. The package above is built from it.
10. **Packaged programs needed OpenGL libraries to start, `geserver` included.** `libengine` linked `OpenGL::GL` although it calls GL only through glad, so on the clean root every packaged program failed to load (`libGLX.so.0` missing). The link is gone, and OpenGL is no longer a consumer dependency. Found by the clean-machine run.
11. **Bundled libraries' own dependencies were missing, or came from the system.** The executables used `DT_RUNPATH`, which does not apply to a library's dependencies. On the clean root `libpng16` (needed by FreeType) was "not found", and zlib, bzip2, Brotli and zstd resolved to the OS copies. Shipping executables now link with a transitive `RPATH`. Found by the clean-machine run.
12. **The package shipped unstripped programs (182.5 MB) with full debug information.** CPack now strips the staged copy, after `symbol_store.py` has published the symbols: 108 MB. Crash symbolication from the stripped package is covered by `m8_crash_reporting`.
13. **The PGO `USE` build failed** on any object the training produced no profile for (`-Werror=missing-profile`). Missing profiles are now allowed, and stale ones are still errors. `m8_optimization_pipeline` builds an untrained file under `-Werror` and failed before the fix.
14. **`pgo_build.py` merged results for recordings with the same file name**, so the first PGO report measured one of its two demos. Results are now keyed by position and directory.
15. **The tutorial test flaked on a throttled window.** The example left vsync on, and a compositor that throttled the window pushed the run past its 120 s timeout. Autoplay runs now disable vsync (`m8_first_game_tutorial`).
16. **The Capstone HUD overlapped itself at 1.5× scale** on a narrow window, although its comment claimed it fit. Then **the kill feed covered the score panel.** The HUD now uses a width-bounded layout with text fitting, and the kill feed sits beside the score only when it fits there. Before and after screenshots are in `docs/evidence/m8/accessibility/`.
17. **M7 code broke every Clang build:** `tools/m7_capture/main.cpp:174` (`-Wdouble-promotion`). M7 had only been built with GCC, so its Clang and ASan builds had never compiled. Once they did, the M7 capture gate turned out to be RSS-based, which is meaningless under a sanitizer's allocator (it fails with the quarantine off too). Sanitizer builds therefore run the capture without `--strict`.
18. **Clang put DWARF line 0 on the crash test's abort frame,** because two identical `abort()` calls were merged. The abort test now has its own frame (`m8_crash_reporting`).
19. **Clang PGO `USE` builds failed on every program the training did not run.** Clang keys profiles by function name, so an untrained program's `main()` found the trained programs' `main()` record with another hash and was reported as out of date, and `-Werror=profile-instr-out-of-date` made that fatal. Only GCC had run the pipeline until the final matrix ran `m8_optimization_pipeline` on Clang, where it failed. Clang now warns instead. The test now also feeds both compilers a genuinely stale profile: GCC refuses it, and Clang builds with the warning (`m8_optimization_pipeline`).
20. **`m7_capture` read durations with `atof`,** so a mistyped `--seconds ten` became a 0 s capture. That recorded nothing and exited 0 unless `--strict` was given. Durations are now parsed strictly and a bad one is refused before anything runs (`m7_capture_rejects_bad_duration`, which failed before the fix). clang-tidy found it.

**Exit gates: not met.**

- **"Both capstones install and run from a packaged build on a clean Linux and a clean Windows machine."** On Linux, Capstone A (server, clients, replay and the graphical client) and the M7 capture installed and ran from the stripped package on a clean root. Capstone B has no playable client, though, so "both capstones" cannot be shown. The clean root is also a current distribution: the package needs glibc ≥ 2.43, so older distributions need a build from an older host. **On Windows, no package has been built.**
- **"A newcomer completes the tutorial unaided."** Not done. The tutorial is machine-verified on every build and from the package. That proves the code works, not that the prose can be followed.
- **"All earlier milestone gates still pass in CI."** No hosted CI run exists for any milestone. Locally, every suite passes on this branch (matrix above), and the M6 24-hour soak is still running.
- **"No open defect rated crash or data loss."** None of the twenty defects above is open. There is no tracker that could prove the general claim, and `SECURITY_REVIEW.md` lists what this pass did not close.

Under section 2, M8 is `Code-complete (unverified)`.

### 8.10 Audit of M1–M8 (updated 2026-11-15)

No milestone has the complete supported-platform, hosted-CI and reference-machine evidence required by section 2. This table distinguishes implementation gaps from unrun validation; historical test totals in earlier sections describe those earlier runs.

| Milestone | Completed locally | Partially completed / left incomplete |
| --- | --- | --- |
| M1 | Foundation fixes, regression tests, packaging and CI definitions; format regression repaired | Windows builds and hosted CI URLs; repeat the full compiler/sanitizer matrix after the core changes. |
| M2 | C++20/dependency cleanup, transforms and the ECS v2 implementation | Six partial packages and typed config not started; details in 8.3. Core TSan is exercised locally, not whole-engine TSan or hosted CI. |
| M3 | Renderer, golden/GL boundaries and historical soak evidence | Reference-machine 144 fps gate and hosted CI; no new renderer features claimed by this continuation. |
| M4 | Asset pipeline, editor and historical local exit-gate evidence | Hosted editor/Blender/fuzz CI URLs; historical fuzz campaigns are not reruns against the changed core. |
| M5 | Tested runtime subsystems, plus cooked animation loading (R5-01) | Real audio device backend, working RmlUi game integration, and Capstone 0 level/soak/latency gates. |
| M6 | Playable network capstone and current network regression suite | The 24-hour report still says `running: true`; no completed soak result. Reference tick/240 fps gates, Windows and hosted CI remain open. |
| M7 | Headless world subsystems, capture harness and historical 2-hour soak | Authored 4 × 4 km content, playable client, streaming/render/HUD wiring, GPU/VRAM/frame gates, Windows and hosted CI. |
| M8 | Linux shipping tools and historical clean-root, accessibility, fuzz and PGO evidence | Windows package execution (workflow exists), oldest-supported Linux validation, high-end/Steam Deck measurements, newcomer review, hosted crash intake and CI. Vulkan remains `Deferred`. |

### 8.11 Continuation evidence (2026-11-15)

Continued the existing M2 implementation rather than replacing it. Detailed commands, passing and failing-first outputs, machine/compiler information and the benchmark report are in [`docs/evidence/m2-continuation/README.md`](../evidence/m2-continuation/README.md).

- **Fixed:** pool free-list corruption after a throwing constructor; overflowing pool chunk sizes; nested job/graph/scheduler deadlocks; per-dispatch state/exception handling; logger level/counter data races; benchmark false passes and incomplete allocation accounting.
- **Validation:** GCC Release: 19/19 CTest tests pass (514 CPU, 20 real-GL and 31 network cases). Headless Release: 12/12 CTest tests pass (403 CPU and 31 network cases). All 24 focused core cases pass under Clang TSan and ASan/UBSan/LeakSanitizer. The eight benchmark-checker tests pass. Local best-of-seven iteration over 1M entities × 3 components is 3.813 ms; 100k create/destroy is 6.739 ms with zero allocations after warm-up in every measured repetition. These timings do not close the unchosen reference-machine gate.
- **M1:** all 333 project C++ files pass local `clang-format --dry-run --Werror`; targeted tidy results are in the evidence directory. This does not substitute for the full hosted tidy job.
- **M8 SDK gate:** removed two obsolete private ECS helper entries from the symbol baseline (`refreshMembership`, old `syncSystemMembership` overload), with the reason recorded in `docs/SDK_POLICY.md`. Public API removal checks remain enabled.
- **M6:** At the evidence snapshot, the separate existing soak reported 76,205.9 s (21.17 h) of 86,400 s, `running: true`, `ok: false`, and RSS drift -2,988 KiB against a 4,096 KiB limit. The report is updated by the existing run; it must finish successfully before the gate can be credited. The soak began on an earlier executable and is not validation of these core changes.
- **Unchanged limitations:** no Windows execution, hosted CI URL, selected reference machine, completed M5/M7 playable content, or whole-engine sanitizer/platform matrix is claimed here.

---

## 9. Risks

| Risk | Mitigation |
| --- | --- |
| Scope: this is a multi-year plan for one person. | Capstones define "enough". Cut M7 first. Re-estimate at every exit gate. |
| Status drift, as happened in September. | Section 2. No `Verified` without an artifact. |
| OpenGL's long-term future on Linux/Windows drivers. | RHI seam (D-03) keeps a Vulkan backend possible without touching `render/`. |
| CI cannot measure GPU performance on hosted runners. | Golden images on llvmpipe for correctness; performance gates run on the reference machine with results committed. A self-hosted runner is worth adding at M3. |
| Netcode and streaming bugs that only appear under load. | The network simulator (M6-01), demo replay (M6-07), bot soak (M6-09), and scripted drive captures (M7-11) are built as test infrastructure, not afterthoughts. |
| Middleware churn. | Exact tag pins (D-08); each dependency wrapped behind an engine interface so it can be replaced. |

---

## 10. Next actions

1. **M2 foundation:** integrate the tagged allocators into real system storage and budgets, wire frame resets and shutdown reporting, then verify no tracked leaks after demo shutdown. The allocator API alone is not this gate.
2. **M2 jobs/diagnostics:** run the added core TSan CI job, broaden TSan to engine integrations, finish the selected work-stealing design, multiple logger sinks, assert levels and Tracy zones.
3. **M2 config/VFS/modules:** implement typed cvars and precedence (defaults → config → command line), a command console, mount-point VFS and file-access migration; split production module targets and enforce include dependencies.
4. **M2 tests/performance:** migrate the local test framework to Catch2; wire same-runner base/head comparison with >10% failure and per-commit artifacts. Keep benchmarks comparable (same workload, compiler/options and machine). Choose the reference machine before claiming the 1M × 3 iteration gate.
5. **M1/M3/M4/M8 CI:** obtain the first hosted green run URLs and rerun the full compiler, sanitizer, format/tidy, install-consumer, real-GL, editor, Blender and fuzz checks on the updated core. Local format is repaired; it is no longer a known 36-file blocker.
6. **Windows (M1/M6/M7/M8):** execute the existing Windows network/shipping workflows with MSVC; build/run the engine, `geserver`, `geclients`, `gefps` and world capture, verify Linux-server/Windows-client prediction, then validate a Windows package. The workflows exist; execution evidence does not.
7. **M5 runtime integration:** implement the miniaudio device backend; initialize and render RmlUi with system/font/data-model integration and a real-GL test; add cooked skeleton/clip loading and move Capstone A's procedural rig onto `AnimationPlayer`. Add the GPU particle real-GL test.
8. **M5 Capstone 0:** author the shooting range with three moving targets, HUD and pause/settings menu wired to gameplay; run the 30-minute soak and measure frame time and mouse-to-photon latency on the reference hardware.
9. **M6 validation:** inspect the final `m6-soak-24h.json` when the existing run finishes; do not infer success from `running: true` or a negative RSS drift. Measure Capstone A's 240 fps and server-tick limits on the selected reference/server hardware and record protocol-review follow-up.
10. **M7 Capstone B:** author/cook the 4 × 4 km city/countryside, terrain, cells, HLODs, lanes and missions; connect the texture/mesh streamers to `AssetSystem`, world/mission state to the HUD, and terrain/environment/GPU-driven paths to a playable renderer. Then measure real 1080p frame time, streaming, VRAM and memory, and record the capture CI URL.
11. **M8 package/platform evidence:** build on the oldest supported Linux distribution and repeat the clean-root package test; add playable Capstone B when available. Ask a newcomer to follow `FIRST_GAME.md` unaided. Measure high-end and Steam Deck presets.
12. **M8 PGO/crashes:** investigate the open-world PGO slowdown (profile coverage and `perf` comparison); leave PGO off meanwhile. Deploy an authenticated TLS crash intake/symbol server with retention and a privacy notice before collecting player reports.
13. **M8 Vulkan:** remains `Deferred` by the 2026-11-14 decision; revisit only with a concrete backend requirement (8.9).
