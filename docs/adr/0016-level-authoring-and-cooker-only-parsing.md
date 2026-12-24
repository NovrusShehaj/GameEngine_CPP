# ADR 0016: Level Authoring Through glTF Extras, Bake Hooks, and Cooker-Only Parsing

- **Status:** Accepted
- **Date:** 2026-11-14
- **Decision IDs:** D-07, D-12
- **Milestones:** M4-06, M4-07

## Context

Levels for both capstones are blocked out in Blender and finished in `geeditor`.
Collision and navigation data are baked from the same geometry but consumed later,
by Jolt (M5) and Recast/Detour (M7). D-12 already says the runtime loads only
cooked data. M4-03 still linked the glTF, image and WAV parsers into
`libengine.a`, however, so "only the cooker parses source formats" was a
convention rather than a property of the binary.

## Decision

1. **Authoring contract = plain glTF node extras.**
   - Blender exports custom object properties as glTF `extras`. The engine reads
     `ge_components` (JSON), `ge_collider`, `ge_collider_layer`,
     `ge_collider_trigger`, `ge_static`, `ge_nav`, `ge_nav_area`, `ge_prefab` and
     `ge_hidden` (`docs/LEVEL_AUTHORING.md`).
   - The add-on (`tools/blender/ge_level_tools`) only types and validates these
     properties. Hand-typed properties cook identically, so Blender is never a
     build or run dependency.
2. **The cooker validates, the runtime trusts.** `gecook` checks `ge_components`
   against the reflection registry, turns `ge_prefab` into an instance, and fails
   the cook on an invalid value instead of dropping it.
3. **Bake hooks.**
   - Collision (`ICollisionBakeHook`) and nav input (`INavMeshBakeHook`) are
     pluggable through a `BakeHookRegistry`.
   - The defaults fit primitives, weld hull points and triangle meshes, and filter
     walkable triangles by slope. They emit data shaped for Jolt and Recast.
   - The registry's signature (hook names and versions) salts every artifact key.
     Replacing a hook therefore recooks exactly the affected assets and records
     provenance.
4. **Source parsers live only in `GameEngine::importers`** (`tools/importers`).
   - That library holds fastgltf, simdjson, simdutf, Basis Universal, zstd,
     `stb_image`, the TGA decoder and WAV import. It links into `gecook`,
     `geeditor` and tests, never into `libengine.a`.
   - `runtime_parser_isolation` (`tests/check_runtime_parsers.cmake`) enforces
     this. It fails if the runtime library defines or references any of their
     symbols, or if any engine source includes their headers.
5. **Every cooked-format reader is fuzzed** (M4-07).
   - The fuzz targets are the 13 libFuzzer targets in `fuzz/`: mesh, texture,
     material, shader, audio, scene, prefab, level, component stream, cook
     manifest, pak, TGA and shader source.
   - The whole project is instrumented (`fuzzer-no-link,address,undefined`).
   - Harnesses re-envelope mutated payloads, so mutations get past the SHA-256
     check and reach the decoders.
   - `scripts/run_fuzz_campaign.py` fails on any crash, leak, timeout or sanitizer
     report.
   - CI runs 60 s per loader on every push and the full 600 s per loader nightly.

## Consequences

- A runtime binary cannot accidentally ship a source-format parser. The check
  failed on a planted include when it was introduced.
- Physics and navigation milestones consume baked data without re-reading
  authoring files. Changing a bake algorithm is a hook version bump, not a clean
  rebuild.
- Fuzzing found a real defect: an unbounded submesh material index allowed
  out-of-memory allocation. The fix validates the index and also bounds-checks
  `baseVertex`. Both have unit tests and regression seeds in `fuzz/corpora/`.
- The add-on is exercised inside Blender (bpy 5.3.0) by `blender_level_roundtrip`,
  locally and in CI's `blender` job.
