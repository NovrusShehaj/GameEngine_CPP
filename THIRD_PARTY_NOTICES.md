# Third-party notices

Source dependency inventory for GameEngine 0.4.0. Full notices are retained in
`docs/licenses/` and installed under `share/GameEngine/licenses/`. See
`docs/dependency-inventory.json` for versions, roles and notice hashes.

This software uses the FreeType Project (https://freetype.org). The FreeType
license applies to that library. ENet protocol.c has a local offsetof fix;
the upstream cache is unchanged. Original capstone map geometry is project content.

| Dependency | Version | Licence | Notice |
| --- | --- | --- | --- |
| GLFW | 3.4 | Zlib | [GLFW](docs/licenses/GLFW.txt) |
| GLM | 1.0.1 | MIT | [GLM](docs/licenses/GLM.txt) |
| meshoptimizer | v1.0.1 | MIT | [meshoptimizer](docs/licenses/meshoptimizer.txt) |
| stb | 9600522de53973336fa033a289858a4354cbb04c | MIT OR Unlicense | [stb](docs/licenses/stb.txt) |
| fastgltf | v1.0.1 | MIT | [fastgltf](docs/licenses/fastgltf.txt) |
| BasisUniversal | v2_50 | Apache-2.0 | [BasisUniversal](docs/licenses/BasisUniversal.txt) |
| BasisUniversal-NOTICE | v2_50 | multiple | [BasisUniversal-NOTICE](docs/licenses/BasisUniversal-NOTICE.txt) |
| BasisUniversal-MIT | v2_50 | MIT | [BasisUniversal-MIT](docs/licenses/BasisUniversal-MIT.txt) |
| BasisUniversal-BSD | v2_50 | BSD-3-Clause | [BasisUniversal-BSD](docs/licenses/BasisUniversal-BSD.txt) |
| zstd | bundled with Basis v2_50 | BSD-3-Clause | [zstd](docs/licenses/zstd.txt) |
| Jolt | v5.6.0 | MIT | [Jolt](docs/licenses/Jolt.txt) |
| ozz-animation | 0.17.0 | MIT | [ozz-animation](docs/licenses/ozz-animation.txt) |
| miniaudio | 0.11.26 | MIT OR Unlicense | [miniaudio](docs/licenses/miniaudio.txt) |
| DearImGui | v1.93.0-docking | MIT | [DearImGui](docs/licenses/DearImGui.txt) |
| RmlUi | 6.3 | MIT | [RmlUi](docs/licenses/RmlUi.txt) |
| RmlUi-containers | 6.3 | MIT | [RmlUi-containers](docs/licenses/RmlUi-containers.txt) |
| ENet | 2662c0de09e36f2a2030ccc2c528a3e4c9e8138a | MIT | [ENet](docs/licenses/ENet.txt) |
| RecastDetour | v1.6.0 | Zlib | [RecastDetour](docs/licenses/RecastDetour.txt) |
| Lua | 5.4.7 | MIT | [Lua](docs/licenses/Lua.txt) |
| OpenSSL | system 3.x; record package version at release | Apache-2.0 | [OpenSSL](docs/licenses/OpenSSL.txt) |
| FreeType | system; record package version at release | FTL | [FreeType](docs/licenses/FreeType.txt) |
| MikkTSpace | 3e895b49d05ea07e4c2133156cfa94369e19e409 | Zlib | [MikkTSpace](docs/licenses/MikkTSpace.txt) |
| simdjson | 5.1.0 | Apache-2.0 OR MIT | [simdjson](docs/licenses/simdjson.txt) |
| simdutf | 9.3.3 | Apache-2.0 OR MIT | [simdutf](docs/licenses/simdutf.txt) |

| glad / Khronos | v0.1.36 | MIT / Apache-2.0 | [glad](docs/licenses/glad.txt) |

## Shared libraries bundled in packages

A package built with `GAMEENGINE_BUNDLE_RUNTIME_DEPS=ON` also ships the build
host's shared libraries that OpenSSL and FreeType need (the C/C++ runtimes,
graphics drivers and display libraries stay on the target system).
`scripts/audit_dependencies.py --package PREFIX` fails if any shipped library
lacks its notice, and records the host package each came from. On the Linux
reference build those are:

| Library | Licence | Notice |
| --- | --- | --- |
| libcrypto (OpenSSL 3) | Apache-2.0 | [OpenSSL](docs/licenses/OpenSSL.txt) |
| libfreetype | FTL | [FreeType](docs/licenses/FreeType.txt) |
| libbrotlicommon / dec / enc | MIT | [Brotli](docs/licenses/brotli.txt) |
| libbz2 | bzip2 (BSD-style) | [bzip2](docs/licenses/bzip2.txt) |
| libpng16 | libpng-2.0 | [libpng](docs/licenses/libpng.txt) |
| libz | Zlib | [zlib](docs/licenses/zlib.txt) |
| libzstd | BSD-3-Clause | [zstd](docs/licenses/zstd.txt) |

Blender is test-only and not distributed. A Windows package bundles the vcpkg
DLLs of the same libraries; run the package audit on that staging directory too.
