# ADR 0012: Offline Asset Cooking (`gecook`), Asset Database, and Versioned Binary Formats

- **Status:** Accepted
- **Date:** 2026-11-13
- **Decision IDs:** D-07, D-08, D-12
- **Milestones:** M4-01, M4-02

## Context

Loading authoring formats (`.gltf`, `.glb`, `.png`, `.tga`, `.wav`, raw `#include` shader trees) directly at runtime has three costs:
1. **Load time & memory overhead:** parsing JSON/text, decoding PNGs, generating mipmaps, computing MikkTSpace tangents, optimizing vertex caches, and simplifying LODs on the user's machine stalls level loads.
2. **Attack surface:** shipping complex third-party authoring parsers in the runtime exposes the client/server to untrusted file-format exploits.
3. **Non-determinism:** artist authoring tools embed timestamps (`WAV` `LIST`/`INFO` chunks, PNG metadata) and unindexed geometry that vary across exports.

## Decision

1. **Asset Database (`M4-01`, `ge::assets::AssetDatabase`):**
   - Every source asset is assigned a stable 128-bit `AssetGuid` stored in a human-readable, deterministic `<asset>.meta` sidecar file alongside the source asset.
   - Moving or renaming an asset alongside its `.meta` sidecar preserves its `AssetGuid` and all references to it.
   - If a source file lacks a `.meta` sidecar on scan, a deterministic UUIDv5-style `AssetGuid` is derived from its normalized relative path so independent checkouts produce identical initial sidecars.
   - `AssetDependencyGraph` records directed edges (`dependent -> dependency`) across shaders (`#include`), materials (textures/shaders), meshes, and scenes, supporting cycle detection and topological invalidation order.
   - `CookCache` tracks content-addressed artifact keys (`SHA-256(sourceBytes || canonicalMeta || cookerSchemaVersion || dependencyArtifactKeys)`), skipping unchanged assets and cascading rebuilds to transitive dependents whenever a dependency or `.meta` changes.

2. **Versioned Cooked Binary Formats (`M4-02`, `ge::assets`):**
   - Every cooked binary starts with a fixed 64-byte little-endian `CookedBinaryHeader`:
     - Magic `GECK` (`0x4B434547`), container version (`1`), `AssetType` (`Mesh`, `Texture`, `Material`, `Shader`, `Audio`, `Scene`), per-type `schemaVersion`, 128-bit `AssetGuid`, 64-bit `payloadByteSize`, and 32-byte `payloadSha256`.
   - Runtime loaders verify magic, type, schema version, exact byte bounds, and SHA-256 payload integrity before reading any field.
   - **Mesh (`.gemesh`):** optimized offline via `zeux/meshoptimizer` (`v1.0.1`, MIT) — vertex deduplication (`meshopt_generateVertexRemap`), vertex cache optimization (`meshopt_optimizeVertexCache`), overdraw optimization (`meshopt_optimizeOverdraw`), vertex fetch optimization (`meshopt_optimizeVertexFetch`), and multi-LOD simplification (`meshopt_simplify`).
   - **Texture (`.getex`):** pre-generated linear-light mip chains encoded into GPU-ready `BC7_SRGB`, `BC7_UNORM`, `BC5_UNORM`, or uncompressed `RGBA8`/`RGBA16F`.
   - **Material (`.gemat`):** scalar PBR factors, alpha mode, and referenced texture/shader `AssetGuid`s.
   - **Shader (`.geshader`):** `#include`-expanded, permutation-baked stage sources with tracked header dependencies.
   - **Audio (`.geaudio`):** metadata-stripped canonical 16-bit signed little-endian PCM frames with sample rate, channel count, peak amplitude, duration, and streaming/loop flags.
   - **Scene (`.gescene`):** double-precision node hierarchy (`D-13`), lights, and mesh/material/texture/audio bindings.

3. **Standalone `gecook` CLI (`tools/gecook`):**
   - Provides `--source`, `--output`, `--asset`, `--force`, `--check`, and `--write-meta` modes with bit-identical deterministic output across repeated and incremental runs.

## Consequences

- Runtime asset loading maps directly to immutable RHI buffer/texture uploads and `Scene` entity instantiation without third-party authoring parsers in the hot path.
- Every cooked artifact is content-hashed, version-checked, and fuzz-testable via its pure-CPU deserializer.
