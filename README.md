# GameEngine_CPP

A C++20 / OpenGL 4.6 Core 3D game engine in active development, featuring a
backend-isolated RHI (`ge::rhi`), a declarative FrameGraph, Clustered Forward+
PBR rendering, cascaded & local-atlas shadows, split-sum IBL, HDR
post-processing, parallel frustum culling with automatic GPU instancing, Dear
ImGui / DebugDraw tooling (**M3 — Renderer v1**), and a handle-based async
runtime asset system, `.gepak` archives, & `gecook` binary cooking pipeline (**M4-01..M4-03**),
plus versioned scene/prefab documents, the `geeditor` level editor, Blender level
authoring, and fuzzed cooked-format loaders (**M4-04..M4-07**), a gameplay
runtime (M5), networked play with Capstone A (M6), open-world systems (M7) and
release engineering (M8): packages, crash reporting, accessibility, an SDK
policy, Lua mods and a first-game tutorial. The roadmap and per-item evidence live in
[`docs/plan/engine-production-plan.md`](docs/plan/engine-production-plan.md).

## Current status

- **C++20, CMake 3.30+, Ninja**, pinned middleware via `CPM.cmake` (`D-07`, `D-08`) with `GAMEENGINE_USE_SYSTEM_DEPS=ON` support.
- **OpenGL 4.6 Core behind `ge::rhi` (`D-02`, `D-03`, `D-04`)**: generated `glad` loader confined strictly to `engine/src/rhi/gl46/`. Automated CTest binary symbol & header checks enforce **zero OpenGL headers or `gl*` symbols outside `rhi/gl46`**. macOS is dropped (`D-02`).
- **Historical M8 validation (before the M2 core rewrite): 492 CPU test cases, 20 real-GL / golden-image test cases and 31 network cases passed** with GCC 16.2 (Debug, Release and the LTO `shipping` preset), Clang 23.1 Release, and Clang 23.1 ASan + UBSan + LeakSanitizer on Mesa OpenGL 4.6. That headless build passed 381 CPU cases and 31 network cases. Current continuation results and remaining validation are recorded in [the M2 evidence](docs/evidence/m2-continuation/README.md).
- **Offline Asset Database, `gecook`, & Async Runtime `AssetSystem` (`M4-01..M4-03`, `D-12`)**: stable 128-bit GUIDs, `.meta` sidecars, cycle-checked dependency DAG, content-hashed cook cache, deterministic `GECK` binaries (`.gemesh`, `.getex`, `.gemat`, `.geshader`, `.geaudio`, `.gescene`), `.gepak` archives (cold-loading Khronos Sponza in `0.56 s`), reference-counted `AssetHandle<T>` streaming on `JobSystem` with main-thread GPU finalization, and `< 20 ms` live hot reload from the cook cache (replacing `AssetManager`).
- **Khronos Sponza (262,267 triangles, 69 BC7/BC5-compressed textures) and a 10,000-instance stress scene** render cleanly with 256 dynamic clustered lights and 4-cascade sun shadows, surviving a **600.0 s (10-minute, 30,496-frame) 1080p soak with zero `GL_KHR_debug` errors**.
- **Scenes, prefabs and the editor (`M4-04`, `M4-05`)**:
  - Canonical, versioned JSON levels and prefabs with nested prefab overrides.
  - Save → open → save is byte-identical, including for a level built entirely in `geeditor`.
  - `geeditor` is a docked Dear ImGui editor with viewport picking, transform gizmos, hierarchy, reflected inspector, asset browser, undo/redo, play-in-editor and a script console.
  - A texture edit on disk appears in the editor viewport in about 0.06 s.
- **Level authoring and loader hardening (`M4-06`, `M4-07`)**:
  - Blender add-on → glTF `ge_*` extras → `gecook` components, colliders, nav input and prefab instances, verified inside Blender (`bpy` 5.3.0).
  - Source-format parsers exist only in `tools/importers`, enforced by `runtime_parser_isolation`.
  - All 13 cooked-format and source readers survive 10 CPU-minutes of libFuzzer + ASan + UBSan each.
- **Dedicated-server build (`-DGAMEENGINE_HEADLESS=ON`, `D-10`)** builds `libengine.a` and `gecook` with zero OpenGL or window symbols.
- **Installed package (`cmake --install`, CPack)** installs `libengine.a`, the tools, the Capstone A programs with their cooked `capstone.gepak`, public headers, licences, docs, the tutorial and the sample mod, consumable out of tree via `find_package(GameEngine 0.4)`. Start with [docs/FIRST_GAME.md](docs/FIRST_GAME.md).
- **Release engineering (M8)**: LTO and measured PGO builds, relocatable Linux packages with bundled libraries and a licence audit, build-ID symbols with a debuginfod-compatible symbol server, in-process crash reports with an intake and symbolication pipeline, opt-in local telemetry, a settings menu with rebinding and accessibility options, English and Spanish HUDs, a versioned SDK with an API-surface check, a Doxygen API reference, and sandboxed Lua server mods ([docs/SHIPPING.md](docs/SHIPPING.md), [docs/MODDING.md](docs/MODDING.md)).

## What works

| Area | State |
| --- | --- |
| Window / context | GLFW 3.4+ OpenGL 4.6 Core context, framebuffer-size events, focus/minimize handling, vsync |
| Main loop | Poll -> fixed-step update -> interpolated render -> swap; bounded catch-up |
| Input | Engine key/mouse enums, pressed/released edges, UTF-8 text input, cursor capture, raw mouse motion |
| ECS & Jobs | Growable generational handles and component types, paged sparse-set pools, multi-component views, command buffers and read/write-set scheduling; parallel-for, async jobs, dependency graphs and a main-thread queue |
| Scene & Camera | ECS-backed quaternion transforms, cached world matrices, double-precision world coordinates with camera-relative GPU matrices (`D-13`) |
| RHI (`ge::rhi`) | OpenGL 4.6 Core backend (`rhi/gl46`) with DSA immutable buffers/textures, persistent-mapped coherent buffers, `KHR_debug` object/pass labels, program interface reflection, redundant-bind state cache, and CPU `MockDevice` |
| Shaders (`M3-02`) | Recursive `#include` preprocessor (cycle & traversal safe), `#define` permutations, link-time uniform/UBO/SSBO reflection cache, timestamp-tracked hot reload |
| Assets & Materials (`M3-03`) | PBR metallic-roughness materials, glTF 2.0 / GLB importer (`fastgltf` + `stb_image` + `MikkTSpace` tangents), KTX2 (`Basis Universal`) transcoding & BC7/BC5 block compression, full mip chains, sRGB-correct pipeline |
| FrameGraph (`M3-04`) | Declared passes, dead-pass culling, automatic `[firstPass, lastPass]` transient texture/buffer aliasing, cached FBO pool, per-pass CPU & double-buffered GPU timer queries |
| Forward+ & Shadows (`M3-05`, `M3-06`) | Depth prepass (`early_fragment_tests`), compute 3D frustum light clustering (`16x9x24`, up to 1,024 point/spot lights), 1x/2x/4x/8x MSAA resolve, 4-cascade texel-snapped directional CSM + PCF, local light shadow atlas |
| HDR & Post (`M3-07`) | Compute split-sum IBL (procedural sky & `.hdr` equirectangular -> irradiance, GGX prefiltered specular, BRDF LUT), half-res SSAO + bilateral blur, exponential height/distance fog, Karis 4-mip HDR bloom, ACES/AgX/Reinhard tone mapping + EV100 exposure, SMAA & Halton-jittered TAA |
| Scene Rendering (`M3-08`) | Extracted `RenderWorld` snapshot isolating simulation from rendering, job-parallel frustum culling, distance/scale LOD selection, front-to-back / back-to-front draw sorting, automatic hardware GPU instancing |
| Tools (`M3-09`) | RHI-native Dear ImGui profiler & pipeline tuning overlay, 3D/2D `DebugDraw` (lines, AABBs, spheres, frustums, axes, grids, 8x8 bitmap text), RenderDoc `KHR_debug` scopes, PNG `Screenshot` capture |
| Asset Pipeline & Runtime (`M4-01..M4-03`) | `AssetDatabase` (GUIDs, `.meta`, DAG, cook cache), `gecook --pak` (`meshoptimizer`, BC7/BC5/HDR, shaders, PCM16, scenes), `.gepak` archives, and async ref-counted `AssetSystem` + hot reload |
| Scenes & Prefabs (`M4-04`) | Reflection registry, canonical JSON `ge.level` / `ge.prefab` documents, nested prefab overrides by diff, per-component versions with upgrade steps, cooked `.gelevel` / `.geprefab` entity tables |
| Editor (`M4-05`) | `geeditor`: docked shell, offscreen viewport with click picking and translate/rotate/scale gizmos, drag-and-drop hierarchy, reflected inspector with override markers and revert, asset browser with drag-to-place, undo/redo with drag merging, play-in-editor, auto-cook + hot reload, script console (`--script`, `--headless`) |
| Level Authoring (`M4-06`) | Blender add-on (`tools/blender/ge_level_tools`), glTF `ge_*` custom-property contract, collision and nav-mesh bake hooks ([`docs/LEVEL_AUTHORING.md`](docs/LEVEL_AUTHORING.md)) |
| Loader Fuzzing (`M4-07`) | 13 libFuzzer targets, `scripts/run_fuzz_campaign.py`; 60 s per loader per push, 600 s nightly |
| Open world (`M7`) | Streamed world partition, origin rebasing, terrain, HLOD, foliage, atmosphere and weather, vehicles, navmesh and behaviour trees, pedestrians and traffic, missions, full-world save, headless capture gates (no playable Capstone B yet) |
| Shipping (`M8`) | `shipping` presets (LTO, static C++ runtime, bundled libraries), `scripts/pgo_build.py`, symbol store and server, crash handler + `crash_report.py`/`crash_intake.py`, SDK version header and API-surface baseline, Doxygen reference, `ui::ClientSettings` (rebinding, accessibility, consent), Lua 5.4 mod sandbox |
| Networking & Capstone A (`M6`) | ENet transport with per-account authenticated encryption, dedicated server (64/128 Hz, console, RCON, rotation, reconnect), schema-driven delta replication with a per-client byte budget and line-of-sight relevance, exact client prediction over the M5 Jolt character, lag-compensated animated hitboxes, demos with deterministic replay, and the `gefps` client with HUD, spectator and replay viewer ([`docs/NETWORKING.md`](docs/NETWORKING.md)) |

## Build

Prerequisites (Linux x86-64):

```bash
# Arch
sudo pacman -S --needed cmake ninja gcc clang glfw glm
# Debian/Ubuntu
sudo apt install cmake ninja-build g++ clang libglfw3-dev libglm-dev libgl1-mesa-dev xvfb
```

CMake 3.30 or newer is required (ozz-animation 0.17.0 needs it). Ubuntu 24.04
ships 3.28, so install a newer one there, for example with `pipx install cmake`
or from Kitware's APT repository.

Configure, build, and test:

```bash
cmake --preset dev-debug
cmake --build --preset dev-debug
ctest --preset dev-debug
```

Run the interactive M3 Forward+ PBR demo (`F3` toggles debug gizmos, `F5` hot-reloads shaders, `F12` saves `demo_capture.png`, `Escape` exits):

```bash
./build/dev-debug/games/demo/demo
```

Cook source assets incrementally into versioned binary artifacts with `gecook`:

```bash
./build/dev-debug/tools/gecook/gecook --source assets --output build/cooked_cache --pak build/game.gepak --verbose
./build/dev-debug/tools/gecook/gecook --output build/cooked_cache --verify
```

Open a project in the editor. The project root is scanned for source assets and cooked into `<project>/.gecache`. Run an automation script windowed or with no window:

```bash
./build/dev-debug/tools/geeditor/geeditor --project path/to/project [--open levels/arena.level]
./build/dev-debug/tools/geeditor/geeditor --project path/to/project --headless \
    --script tests/fixtures/editor_project/build_arena.gescript
```

Fetch Khronos Sponza (`assets/sponza/Sponza.gltf`) and run the 1080p Sponza + 10,000-instance benchmark & `KHR_debug` soak harness:

```bash
python3 scripts/fetch_sponza.py
./build/dev-release/tests/m3_sponza_perf_soak --width 1920 --height 1080 --bench-frames 200 --soak-seconds 10
```

## Options

| Option | Default | Meaning |
| --- | --- | --- |
| `GAMEENGINE_BUILD_TESTS` | ON | Build CPU, Golden GL and symbol-isolation tests |
| `GAMEENGINE_BUILD_BENCHMARKS` | ON (top-level) | Build `ge_bench`; registers allocation and report-validation tests when tests are enabled |
| `GAMEENGINE_BUILD_TOOLS` | ON (top-level) | Build the tools: `gecook`, `geeditor` (windowed builds), and the importers |
| `GAMEENGINE_ENABLE_EDITOR` | OFF | Build `geeditor` even when tools are otherwise off; implies `GAMEENGINE_BUILD_TOOLS` |
| `GE_BLENDER_PYTHON` / `GE_BLENDER_EXECUTABLE` | empty | Python with `bpy`, or a Blender binary, for the `blender` CTest label |
| `GAMEENGINE_BUILD_DEMO` | ON | Build the interactive M3 demo; forced off in headless builds |
| `GAMEENGINE_HEADLESS` | OFF | Dedicated-server build: no window, GL, or GLFW (`D-10`) |
| `GAMEENGINE_USE_SYSTEM_DEPS` | OFF | Prefer system-installed packages before CPM fetch (`D-08`) |
| `GAMEENGINE_WARNINGS_AS_ERRORS` | OFF | Treat project warnings as errors (`-Werror` / `/WX`) |
| `GAMEENGINE_ENABLE_SANITIZERS` | OFF | AddressSanitizer + UndefinedBehaviorSanitizer |
| `GAMEENGINE_BUILD_FUZZERS` | OFF | libFuzzer targets (Clang only) |

## Repository layout

```
engine/include/<module>/                         public headers (installed); modules: animation, assets,
                                                 audio, core, ecs, gameplay, physics, render, rhi, scene, ui
engine/src/<module>/                             implementation (`rhi/gl46` sole GL boundary)
tools/importers                                  source-format parsers, linked by tools only (`D-12`)
tools/gecook                                     offline asset cooker library & CLI (`M4-02`, `M4-06`)
tools/geeditor                                   editor core library + Dear ImGui application (`M4-05`)
tools/blender                                    Blender level-authoring add-on (`M4-06`)
docs/adr/                                        architecture decision records
games/demo                                       M3 Forward+ PBR demo executable
tests/                                           CPU, Real-GL, Golden PNGs (`tests/golden/`), Sponza soak
tests/{consumer,install_consumer}                add_subdirectory & find_package consumers
fuzz/                                            libFuzzer targets and seed corpora
cmake/                                           CPM, pinned dependencies, warnings, sanitizers, LSan suppressions
scripts/fetch_sponza.py                          fetches Khronos Sponza glTF 2.0 sample scene
```

## Platform support

| Platform | Status |
| --- | --- |
| Linux x86-64 (GCC, Clang) | Primary; historical full matrix and current M2 continuation results are linked above |
| Linux x86-64 headless | Builds and passes with zero GL/GLFW symbols |
| Windows x86-64 (MSVC) | Unverified locally (CI pending) |
| macOS | Dropped at M3 (`D-02`: macOS caps OpenGL at 4.1) |

## License

MIT. See `LICENSE` and `docs/DEPENDENCIES.md`.


Capstone A (M6), an original 5v5 round-based shooter, builds as `geserver`
(dedicated server, headless or windowed), `geclients` (scripted network
players), `gedemo` (replay verification) and `gefps` (the rendered client:
play, spectate, replay viewer, benchmark). See [NETWORKING.md](docs/NETWORKING.md)
for setup, accounts, RCON and the measurement tools. M6 is
`Code-complete (unverified)`: some exit gates are met on this machine and
others are still open (no hosted CI, no Windows build, the 240 fps
reference-machine gate). Section 8.7 of the
[plan](docs/plan/engine-production-plan.md) records each gate and its evidence.
