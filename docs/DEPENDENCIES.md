# Dependencies

Managed reproducibly via `cmake/CPM.cmake` (`v0.43.2`) and `cmake/Dependencies.cmake` (`D-07`, `D-08`, `D-09`, `D-12`; see [`docs/adr/0007-m3-middleware-and-cpm-pins.md`](adr/0007-m3-middleware-and-cpm-pins.md) and [`docs/adr/0012-offline-asset-cooking-gecook.md`](adr/0012-offline-asset-cooking-gecook.md)).

## Toolchain

- CMake 3.30+ (ozz-animation 0.17.0 requires it) and Ninja
- C++20 compiler (GCC 13+, Clang 17+, MSVC 19.38+)
- OpenGL 4.6 Core driver (or Mesa `llvmpipe` for headless/CI software rasterization)

## Pinned Middleware & Licences

| Package | Version / Commit Pin | Licence | Role |
| --- | --- | --- | --- |
| `glfw/glfw` | `3.4` (or system `>= 3.3`) | Zlib | Windowing, OpenGL 4.6 context, Wayland/X11/Win32 input |
| `g-truc/glm` | `1.0.1` (or system `>= 0.9.9`) | MIT | Vectors, matrices, quaternions, double-precision world math |
| `Dav1dde/glad` | `v0.1.36` (generated in `engine/src/rhi/gl46/glad/`) | MIT | Private OpenGL 4.6 Core + `KHR_debug` + BPTC/RGTC/S3TC/Aniso loader |
| `spnda/fastgltf` | `v1.0.1` (+ `simdjson` `5.1.0`, `simdutf` `9.3.3`) | MIT / Apache-2.0 | glTF 2.0 / GLB scene, mesh, material, and punctual light import |
| `zeux/meshoptimizer` | `v1.0.1` | MIT | Offline mesh vertex-cache, overdraw, vertex-fetch optimization & LOD simplification (`M4-02`) |
| `nothings/stb` | `9600522de53973336fa033a289858a4354cbb04c` | MIT / Public Domain | `stb_image` (PNG/JPG/HDR) & `stb_image_write` (PNG screenshots) |
| `mmikk/MikkTSpace` | `3e895b49d05ea07e4c2133156cfa94369e19e409` | Zlib | Orthonormal tangent-space generation |
| `BinomialLLC/basis_universal` | `v2_50` (`transcoder` + `zstddeclib`) | Apache-2.0 | KTX2 UASTC/ETC1S transcoding to GPU BC7 / BC5 |
| `ocornut/imgui` | `v1.93.0-docking` | MIT | In-engine frame stats profiler & pipeline controls UI; `geeditor`'s docked shell (`M4-05`) |

## System Package Mode (`D-08`)

Pass `-DGAMEENGINE_USE_SYSTEM_DEPS=ON` to prefer distro-installed packages before falling back to CPM. Set `CPM_SOURCE_CACHE` (defaults to `.cpmcache/`) to share fetched archives across build presets.

## Tool-only and test-only dependencies

`tools/importers` holds the source-format parsers (fastgltf, simdjson, simdutf, Basis Universal, zstd, `stb_image`). Only `gecook`, `geeditor` and the tests link it; `libengine.a` never does (`D-12`, enforced by the `runtime_parser_isolation` CTest).

| Package | Pin | Licence | Role |
| --- | --- | --- | --- |
| Blender `bpy` (PyPI) | `5.3.0` (Python 3.13) | GPL-2.0-or-later | Test only: runs the level-authoring add-on inside Blender (`blender` CTest label, CI `blender` job). Not linked, not shipped. |


M6 adds private ENet 1.3.18 (MIT), commit
`2662c0de09e36f2a2030ccc2c528a3e4c9e8138a`, fetched by CPM, and platform OpenSSL
3 (Apache-2.0; `libssl-dev` on Debian/Ubuntu). Both are required in headless
builds. See [ADR 0017](adr/0017-headless-network-match-and-authenticated-enet.md)
for the OpenSSL system-version policy and the narrow ENet UBSan patch.
