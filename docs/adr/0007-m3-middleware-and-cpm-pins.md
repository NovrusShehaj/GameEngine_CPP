# ADR 0007: M3 Middleware Selection and CPM Tag Pinning

- **Status:** Accepted
- **Date:** 2026-11-13
- **Decision IDs:** D-07, D-08, D-09

## Context

M3 requires glTF 2.0 parsing, PNG/JPEG/HDR image decoding and PNG screenshot encoding, tangent-space generation, KTX2/Basis Universal BC7/BC5 texture transcoding, and an immediate-mode tools UI. Writing any of these in-house adds maintenance surface and security risk without differentiating the engine.

## Decision

Manage dependencies via `CPM.cmake` (`v0.43.2`) in `cmake/Dependencies.cmake` with exact pinned tags/commits and `GAMEENGINE_USE_SYSTEM_DEPS=ON` support for distro packaging:

| Dependency | Pinned Tag / Commit | Licence | Purpose |
| --- | --- | --- | --- |
| `glfw/glfw` | `3.4` (or system `>= 3.3`) | Zlib | Window, Wayland/X11/Win32 context, raw mouse |
| `g-truc/glm` | `1.0.1` (or system `>= 0.9.9`) | MIT | Linear algebra, quaternions, double-precision math |
| `Dav1dde/glad` | `v0.1.36` (generated in-tree) | MIT | OpenGL 4.6 Core + extension loader (`rhi/gl46`) |
| `spnda/fastgltf` | `v1.0.1` (+ `simdjson` `5.1.0`, `simdutf` `9.3.3`) | MIT / Apache-2.0 | glTF 2.0 / GLB scene, mesh, material importer |
| `nothings/stb` | `9600522de53973336fa033a289858a4354cbb04c` | MIT / Public Domain | `stb_image` (PNG/JPG/HDR) & `stb_image_write` (PNG screenshots) |
| `mmikk/MikkTSpace` | `3e895b49d05ea07e4c2133156cfa94369e19e409` | Zlib | Deterministic tangent-space generation |
| `BinomialLLC/basis_universal` | `v2_50` (`transcoder` + `zstddeclib`) | Apache-2.0 | KTX2 UASTC/ETC1S transcoding to BC7 / BC5 |
| `ocornut/imgui` | `v1.93.0` | MIT | In-engine tools overlay & frame profiler UI |

Third-party implementations used inside `engine` are compiled as private `OBJECT` libraries folded directly into `libengine.a`, keeping `GameEngineTargets.cmake` clean for `find_package(GameEngine)` consumers and isolating vendor sources from project `-Werror` and `clang-tidy`.

## Consequences

- Every dependency has an audited permissive licence (MIT, Apache-2.0, Zlib, Public Domain) and an immutable pin.
- Headless builds (`GAMEENGINE_HEADLESS=ON`) skip graphics/UI dependencies (`glad`, `glfw`, `imgui`) and retain zero GL/window symbols.
