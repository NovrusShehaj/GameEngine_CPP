# Architecture

Current engine structure and invariants through **M3 (Renderer v1)** and **M4-01..M4-02 (Asset Database & `gecook`)**. Milestone
plans and status live in
[`.agents/engine-production-plan.md`](../.agents/engine-production-plan.md), and
architecture decision records live in [`docs/adr/`](adr/).

## Layers and Binary Isolation

```
core/        log, clock, frame clock, events, input, asset paths, job_system,
             transforms (double + quat), camera, scene       (no GLFW, no OpenGL)
ecs/         registry, component pools, deferred edits       (depends on core only)
assets/      SHA-256, 128-bit AssetGuid, .meta sidecars, AssetDatabase,
             AssetDependencyGraph, CookCache, GECK cooked binary codecs (pure CPU)
rhi/         IDevice, ICommandList, resources, MockDevice;
             rhi/gl46: OpenGL 4.6 Core + generated glad      (SOLE OpenGL boundary)
render/      ShaderSystem, Mesh, Material, KTX2/BC7/BC5, GltfImporter, FrameGraph,
             ClusteredLightManager, ShadowRenderer, IblGenerator, PostProcessor,
             RenderWorld, SceneRenderer, DebugDraw, Screenshot, ImGuiLayer
resources/   TGA decoder (pure CPU), AssetManager (RHI textures, shaders, glTF)
platform     window.cpp (GLFW 4.6 Core), Application (loop + RHI + JobSystem)
tools/gecook offline incremental deterministic asset cooker (`meshoptimizer`,
             KTX2/BC7/BC5/HDR, glTF/OBJ, shader permutations, WAV PCM16, scenes)
```

Two build-enforced invariants keep the boundaries honest:
1. **`GAMEENGINE_HEADLESS=ON` (`D-10`)** omits platform, `rhi/gl46`, and `render/`, producing a `libengine.a` verified by `nm` to reference **zero** OpenGL or window symbols.
2. **RHI Isolation (`D-03`, `gl_symbol_isolation` CTest + source include scan)** inspects every compiled `.o` object outside `engine/src/rhi/gl46/` with `nm -u` and scans all `.h/.cpp/.inl` files to guarantee **zero `<GL/...>` / `glad.h` includes and zero `gl*` / `glad_*` symbol references outside `rhi/gl46`**. Even `window.cpp`, `Application.cpp`, and `imgui_layer.cpp` compile with `GLFW_INCLUDE_NONE` and `ImGui_ImplGlfw_InitForOther`.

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

## Offline Asset Database & `gecook` Pipeline (`M4-01`, `M4-02`, `D-12`)

- **Identity & Sidecars**: `AssetDatabase` assigns every source asset a stable 128-bit `AssetGuid` persisted in `<asset>.meta`, surviving renames/moves and rejecting duplicate GUID collisions or dependency cycles.
- **Incremental Cascade Cache**: `CookCache` computes recursive SHA-256 artifact keys over source bytes, canonical `.meta` import settings, cooker schema version, and all upstream dependency keys (`#include` headers, `.shader` stages, `.mat` textures/shaders, `.scene`/`.gltf` references), restoring previously cooked artifacts from content-addressed `blobs/` when content reverts.
- **Versioned `GECK` Binaries**: every `.gemesh`, `.getex`, `.gemat`, `.geshader`, `.geaudio`, and `.gescene` carries a 68-byte header with magic, container version, asset type, schema version, `AssetGuid`, byte size, and SHA-256 payload digest verified prior to deserialization.
