# Architecture

Current engine structure and invariants: the renderer (M3), asset pipeline and
editor (M4), gameplay runtime (M5), networking (M6), open world (M7) and
shipping layers (M8). Milestone plans and per-milestone status live in
[`docs/plan/engine-production-plan.md`](plan/engine-production-plan.md), and
architecture decision records live in [`docs/adr/`](adr/).

## Layers and Binary Isolation

```
core/        log, clock, frame clock, events, input, asset paths, job_system,
             transforms (double + quat), camera, scene       (no GLFW, no OpenGL)
ecs/         registry, component pools, deferred edits       (depends on core only)
assets/      SHA-256, 128-bit AssetGuid, .meta sidecars, AssetDatabase,
             CookCache, GECK binary codecs, PakArchive (.gepak), async AssetSystem
rhi/         IDevice, ICommandList, resources, MockDevice;
             rhi/gl46: OpenGL 4.6 Core + generated glad      (SOLE OpenGL boundary)
render/      ShaderSystem, Mesh, Material, KTX2/BC7/BC5, GltfImporter, FrameGraph,
             ClusteredLightManager, ShadowRenderer, IblGenerator, PostProcessor,
             RenderWorld, SceneRenderer, DebugDraw, Screenshot, ImGuiLayer
scene/       reflection registry, canonical JSON documents (levels, prefabs,
             nested overrides), cooked entity tables, model instantiation
platform     window.cpp (GLFW 4.6 Core), Application (loop + RHI + JobSystem)

tools/importers  every source-format parser (fastgltf, simdjson, Basis, zstd,
                 stb_image, TGA, WAV); linked by tools and tests, never by the engine
tools/gecook     offline incremental deterministic cooker (meshoptimizer, BC7/BC5/HDR,
                 glTF/OBJ, shaders, PCM16, levels/prefabs, collision + nav bake hooks)
tools/geeditor   geeditor_core (document, undo/redo, picking, gizmos, play-in-editor,
                 script console) + geeditor_ui (Dear ImGui docking shell)
```

Three build-enforced invariants keep the boundaries honest:
1. **`GAMEENGINE_HEADLESS=ON` (`D-10`)** omits platform, `rhi/gl46`, and `render/`, producing a `libengine.a` verified by `nm` to reference **zero** OpenGL or window symbols.
2. **RHI Isolation (`D-03`, `gl_symbol_isolation` CTest + source include scan)** inspects every compiled `.o` object outside `engine/src/rhi/gl46/` with `nm -u` and scans all `.h/.cpp/.inl` files to guarantee **zero `<GL/...>` / `glad.h` includes and zero `gl*` / `glad_*` symbol references outside `rhi/gl46`**. Even `window.cpp`, `Application.cpp`, and `imgui_layer.cpp` compile with `GLFW_INCLUDE_NONE` and `ImGui_ImplGlfw_InitForOther`.
3. **Cooker-only parsing (`D-12`, `runtime_parser_isolation` CTest)** fails if `libengine.a` defines or references any fastgltf, simdjson, simdutf, Basis, zstd, `stb_image`, TGA or WAV symbol, or if any engine source includes their headers. The runtime loads only cooked GECK data ([ADR 0016](adr/0016-level-authoring-and-cooker-only-parsing.md)).

## RHI (`ge::rhi` & `rhi/gl46`)

- **OpenGL 4.6 Core (`D-02`, `D-04`)** loaded via generated `glad` (`engine/src/rhi/gl46/glad/`).
- **Direct State Access & Immutable Storage**: `glCreateBuffers` + `glNamedBufferStorage` (including `GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT` for persistent CPU->GPU buffers), `glCreateTextures` + `glTextureStorage2D/3D/2DMultisample`, `glCreateSamplers`, `glCreateVertexArrays`, `glCreateFramebuffers`.
- **Monotonic 64-bit Resource UIDs & State Cache**: every `RhiResource` receives a non-recycling 64-bit `resourceUid()`, allowing `Gl46CommandList` to skip redundant FBO, pipeline, program, VAO, VBO/IBO, UBO/SSBO, and texture/sampler binds without aliasing driver-recycled `GLuint` handles.
- **Link-Time Reflection**: `GL_PROGRAM_INTERFACE_QUERY` populates `ShaderReflection` (uniform locations, UBO bindings/sizes, SSBO bindings) once at link time — zero per-draw uniform string lookups.
- **Diagnostics**: `GL_KHR_debug` labels every GPU object (`glObjectLabel`), emits RenderDoc pass scopes (`glPushDebugGroup`/`glPopDebugGroup`), and counts high-severity/API errors via `glDebugMessageCallback`.

## FrameGraph (`M3-04`)

`FrameGraph` compiles each frame's pass DAG, culls unreferenced passes, computes exact `[firstPass, lastPass]` transient resource lifetimes, aliases physical GPU textures/buffers and cached `IFramebuffer`s through `TransientResourcePool`, and records per-pass CPU + double-buffered non-stalling `GL_TIME_ELAPSED` GPU timings.

## Clustered Forward+ Pipeline (`M3-05`..`M3-08`)

Per-frame execution order inside `SceneRenderer::renderFrame(const RenderWorld&)`:

1. **Snapshot & Parallel Culling (`M3-08`, `D-13`)**: `RenderWorldExtractor` snapshots camera, lights, and renderables from `Scene`, converting double-precision world coordinates into camera-relative single-precision matrices. `JobSystem::parallelFor` frustum-culls objects/submeshes, selects mesh LODs, sorts draws, and coalesces identical `(mesh, lod, subMesh, material)` runs into single `drawIndexedInstanced` batches backed by `SSBO:Instances`.
2. **`ShadowCascades` & `ShadowAtlas` (`M3-06`)**: 4 directional cascades (`DEPTH32F` 2D array) using practical logarithmic/uniform splits, quantized bounding spheres, and absolute double-precision light-space texel snapping (eliminating camera-pan shadow shimmer) + 4-tap rotated Poisson hardware PCF; plus a `2048x2048` tiled local shadow atlas for shadow-casting spot/point lights.
3. **`ClusterLightCull` (`M3-05`)**: OpenGL 4.6 compute shader subdivides the view frustum into `16 x 9 x 24 = 3,456` logarithmic-depth clusters and assigns up to 1,024 dynamic point & spot lights.
4. **`DepthPrepass` -> `MsaaDepthResolve` -> `SSAO` + `SSAOBlur`**: lays down exact geometry depth (`invariant gl_Position`) and computes current-frame half-resolution hemisphere SSAO with depth-preserving bilateral blur before color shading.
5. **`ForwardPlusPBR` -> `MsaaColorResolve`**: shades Cook-Torrance GGX metallic-roughness (`layout(early_fragment_tests) in;` on the opaque permutation; `ALPHA_MASK` permutation for foliage), normal maps (RGBA8 and 2-channel BC5 RG with Z reconstruction), split-sum IBL (diffuse irradiance cubemap + 5-mip GGX prefiltered specular cubemap + 2D BRDF LUT), CSM + local atlas shadows, and exponential height/distance fog with sun inscattering.
6. **`BloomDown0..3` -> `BloomUp2..0` -> `ToneMap` -> `SMAA` / `TAA` (`M3-07`)**: 13-tap Karis firefly-suppressed progressive HDR bloom, ACES Filmic / AgX / Reinhard tone mapping with EV100 exposure, and selectable SMAA edge AA or 8-sample Halton(2,3) depth-reprojected YCoCg-clipped Temporal AA.
7. **`PresentAndDebugDraw` + `ImGuiLayer` (`M3-09`)**: presents final sRGB LDR output, flushes batched 3D/2D `DebugDraw` primitives/bitmap labels, and renders the RHI-backed Dear ImGui frame profiler & live controls HUD.

## Offline Asset Database, `gecook`, & Runtime `AssetSystem` (`M4-01..M4-03`, `D-12`)

- **Identity & Sidecars (`M4-01`)**: `AssetDatabase` assigns every source asset a stable 128-bit `AssetGuid` persisted in `<asset>.meta`, surviving renames/moves and rejecting duplicate GUID collisions or dependency cycles.
- **Incremental Cascade Cache & `GECK` Binaries (`M4-01`, `M4-02`)**: `CookCache` computes recursive SHA-256 artifact keys over source bytes, canonical `.meta` settings, schema version, and upstream dependency keys, restoring reverted edits from `blobs/`. Every `.gemesh`, `.getex`, `.gemat`, `.geshader`, `.geaudio`, `.gescene`, `.geskel`, and `.geclip` carries a 68-byte SHA-256-authenticated header.
- **Cooked animation (`R5-01`, `M5-04`)**: a glTF's skins and animations cook into `.geskel` (joint names, parents and rest pose, plus a SHA-256 over that joint identity) and `.geclip` (skeleton GUID and identity hash, rectangular per-joint tracks, named event tracks). `gecook` resamples every channel at a fixed rate and orders joints depth-first; the runtime rebuilds the ozz objects through `buildSkeletonFromCooked`/`buildClipFromCooked`, so the shipped binary carries no offline baker (D-12). `AssetSystem` loads them like any CPU asset, and a clip whose recorded identity hash no longer matches its skeleton fails instead of posing wrongly.
- **`.gepak` Archives & Async Runtime `AssetSystem` (`M4-03`)**: `PakArchive` packs 64-byte-aligned `GECK` payloads behind a SHA-256-verified TOC with lock-free parallel `pread` support. `AssetSystem` (replacing `AssetManager`) returns reference-counted `AssetHandle<T>`s, decodes files/paks off-thread on `JobSystem`, finalizes RHI GPU uploads on the main thread via `processMainThreadQueue()`, evicts zero-ref slots via `collectGarbage()`, and hot-reloads updated cook-cache artifacts in place via `pollHotReload()` (propagating reloaded textures directly into live `Material`s).

## Scenes, Prefabs, and Level Authoring (`M4-04`, `M4-06`)

- **One reflection registry** describes every component. JSON, the binary component stream, the editor inspector and prefab diffs all read it ([ADR 0014](adr/0014-scene-prefab-documents-and-overrides.md)).
- **Documents are canonical JSON** (`ge.level` / `ge.prefab`, format 2, per-component `$version` with upgrade steps). A prefab instance stores only its diff against the prefab. Save → open → save is byte-identical.
- **The runtime loads cooked entity tables** (`.gelevel`, `.geprefab`), flattened parents-first by `gecook`. Artifact keys are salted with the component-registry signature and the bake-hook signature.
- **Blender → glTF extras (`ge_*`) → `gecook`** turns custom properties into components, colliders, nav input and prefab instances ([`LEVEL_AUTHORING.md`](LEVEL_AUTHORING.md)).

## Editor (`M4-05`)

`geeditor_core` owns all editor behaviour and is tested on the CPU. `geeditor_ui` is a Dear ImGui docking shell over it ([ADR 0015](adr/0015-geeditor-architecture.md)):

- Entities are addressed by document path.
- Structural edits are document snapshots. Property edits merge per drag.
- Play-in-editor runs in a separate world.
- The viewport is an offscreen `SceneRenderer` target fed by the same `AssetSystem` the game uses. A source watcher cooks edits in-process and hot-reloads them.

## Networking and the competitive match (`M6`)

`net/` and the shooter parts of `gameplay/` build in both the windowed and the headless library, so the dedicated server links the same simulation the client predicts with ([ADR 0017](adr/0017-headless-network-match-and-authenticated-enet.md), [ADR 0018](adr/0018-capstone-a-netcode-and-client.md), [`NETWORKING.md`](NETWORKING.md)).

```
net/transport      INetTransport over private ENet 1.3.18; NetworkSimulator (latency, jitter, loss, reorder)
net/security       per-account HMAC handshake, Ed25519 server identity, X25519 + ChaCha20-Poly1305 records
net/protocol       strict v2 message codecs (hello … snapshot, input bundles, acks, RPC text)
net/replication    reflected-component schema, quantizing codecs, bit-packed deltas against ACKed
                   baselines, per-viewer audience/relevance filters, priority accumulator + byte budget
net/session        DedicatedServer (fixed 64/128 Hz tick, console, RCON, rotation, reconnect, demos)
                   and NetworkClient (clock sync, prediction, reconciliation, interpolation)
net/lag_compensation  200 ms history of posed hitbox capsules; rewound, wall-occluded traces
net/demo           versioned recordings of every applied tick, replayed and checked by state hash
gameplay/fps_*     the map (cooked level → MapData → Jolt world, waypoints), the pawn step, bots
gameplay/competitive_match   rounds, teams, economy, plant/defuse, damage; one deterministic applyTick
games/capstone_fps geserver, geclients, gedemo (headless and windowed) and gefps (windowed client)
```

Two rules keep prediction exact. The server and the client advance a pawn with the same function (`gameplay::stepPawn`: M5 Jolt `CharacterController` restore → update → capture, integer aim angles, an integer spread RNG, Jolt built `CROSS_PLATFORM_DETERMINISTIC`). And every server change to a pawn outside the command stream (spawn, death, purchase, freeze, a skipped command) bumps a per-player epoch, so a client can tell a legitimate override from a desynchronization and counts only the latter as a prediction error.

## Gameplay runtime (`M5`)

```
physics/     PhysicsWorld over Jolt (CROSS_PLATFORM_DETERMINISTIC): layers, queries, fixed-step
             history, contact events; CharacterController (Jolt CharacterVirtual)
animation/   Skeleton/Clip over ozz; AnimationPlayer: blends, state machines, additive layers,
             root motion, IK, events. Offline builders live in tools/importers (D-12)
audio/       AudioBackend (null and recording backends; no device backend yet), mixer buses,
             priority voice stealing, attenuation, cones, occlusion through physics rays
ui/          GameUI over RmlUi (it does not draw yet: plan 8.6), localization tables,
             shipping settings (quality presets, accessibility, persisted client settings)
gameplay/    GameMode, weapons, damage, pickups, triggers, AI; versioned save system over the
             reflection registry; hot-reloaded game modules behind a C ABI (D-11)
core/        InputMapping: actions and axes, contexts, curves, rebinding, text serialization
```

Every middleware library is folded into `libengine.a` as object files and stays
behind an engine header (D-07); none reaches the installed export set.

## Open world (`M7`)

```
world/       WorldPartition (streamed grid cells), origin rebasing (D-13), terrain heightfield
             with quadtree LOD and sculpt/paint tools, HLOD and impostors, foliage instancing,
             environment (atmosphere, time of day, clouds, weather), population (pedestrians,
             lane-graph traffic, simulation LOD), world map, streaming telemetry
render/      GPU-driven submission (multi-draw indirect, Hi-Z culling), texture and mesh
             streaming under a VRAM budget, terrain and sky passes
physics/     vehicles on Jolt's WheeledVehicleController; audio/vehicle_audio for engine and tyres
ai/          Recast bake + Detour tiled navmesh streamed per cell; behaviour trees
gameplay/    missions and checkpoints; full-world save (scene, cells, population, environment,
             missions, vehicles) in one versioned document
tools/m7_capture  headless fly- and drive-through captures with streaming and memory gates
```

There is no playable Capstone B client yet; M7 is exercised through
`m7_capture` and its tests (plan 8.8).

## Shipping (`M8`)

```
core/version.h            generated SDK version; sdkVersion()/sdkCompatible() catch a
                          header/library mismatch (docs/SDK_POLICY.md)
core/atomic_file          exclusive same-directory temporaries + atomic replace (saves, settings)
diagnostics/crash_handler in-process crash capture: async-signal-safe report with the stack and
                          every module's build ID, then the original signal (minidump on Windows)
diagnostics/performance   opt-in aggregate frame timings, written locally only
ui/shipping_settings      quality presets, accessibility, the persisted ClientSettings, the
                          shared team palette, Capstone localization
scripting/lua_sandbox     Lua 5.4 (compiled as C++, private) for untrusted mods: no I/O/OS/
                          debug/coroutines, instruction + wall-clock + memory budgets
net/transport             ConnectLimits: per-address and global CONNECT rate limits in ENet's
                          intercept hook, peers per address capped
scripts/                  symbol_store, symbol_server (debuginfod), crash_report (symbolicate,
                          submit, core), crash_intake, pgo_build, api_surface,
                          audit_dependencies, check_package
cmake/                    Shipping.cmake (LTO, PGO, build IDs, static C++ runtime),
                          Packaging.cmake (bundled runtime libraries, notices, CPack),
                          Documentation.cmake (Doxygen API reference)
```

The crash pipeline crosses process boundaries on purpose. The game writes a
report and dies with its original signal. A separate tool submits the report,
and only when someone runs it. The intake service symbolicates by build ID
against the symbol server. Nothing in the engine opens a network connection
for diagnostics. Presentation settings (quality, accessibility, language) never
reach simulation or networking code. Server mods observe the match through
`DedicatedServer`'s event listener and can only log and announce, so demos and
prediction stay exact. See [SHIPPING.md](SHIPPING.md),
[SECURITY_REVIEW.md](SECURITY_REVIEW.md) and [MODDING.md](MODDING.md). The
Doxygen API reference is opt-in (`GAMEENGINE_BUILD_API_DOCS=ON`).
