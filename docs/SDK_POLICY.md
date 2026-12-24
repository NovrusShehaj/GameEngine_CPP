# SDK version and compatibility policy

The SDK is 0.4.0 and follows semantic versioning.

## Versions

- **Major 0:** a minor release (0.4 → 0.5) may break source compatibility; a
  patch release (0.4.0 → 0.4.1) fixes defects and must not remove or change
  public API.
- **From 1.0:** only a major release may break; minor releases add.
- `find_package(GameEngine 0.4)` accepts 0.4.x only (`SameMinorVersion`), and
  checks the architecture. Request an exact version for reproducible builds.
- `core/version.h` gives the version as macros (`GE_VERSION_MAJOR`,
  `GE_VERSION_MINOR`, `GE_VERSION_PATCH`, `GE_VERSION_STRING`) and as
  `ge::kHeaderSdkVersion`. `ge::sdkVersion()` reports what the linked library
  was built as, and `ge::sdkCompatible()` says whether the two may be used
  together. Every Capstone program checks it at start; games should too.

## What is public

Public API is exactly:

- the headers installed under `include/`, listed in `CMakeLists.txt`
  (`GAMEENGINE_PUBLIC_HEADERS`) plus the generated `core/version.h`;
- the functions and data those headers declare.

Internal headers, `engine/src`, vendored layouts and undocumented symbols carry
no promise. Deprecations need a migration note one minor release before
removal.

`docs/api/surface-0.4.txt` records the 0.4 surface: the header list and every
strong exported `ge::` symbol. The `m8_api_surface` test fails when a build
lacks anything in it, so a patch cannot remove API by accident. Additions pass,
are listed, and are recorded with `scripts/api_surface.py record` when the next
minor version ships. The record comes from a windowed GCC build without LTO.

The symbol scan is conservative: it can also capture private implementation
members. The M2 ECS rewrite removed two such entries from this baseline,
`ECSManager::refreshMembership` and the old `syncSystemMembership` overload.
The M3-M4 review fixes removed a third, `AssetSystem::makeRoomLocked(unsigned
long)`, which became a private per-table template, and the M5 review fixes a
fourth, the old `AnimationPlayer::sampleBlend` overload, which now takes the
clips to sample. All four were private; their removal does not waive checks
for public API changes.

## ABI

This is a static C++20 SDK, not a stable ABI. Build games and modules with the
same compiler, standard library, architecture, configuration, compile
definitions and SDK as the library. Do not mix MSVC CRT variants or Debug and
Release libraries.

The game-module factory has C linkage but returns C++ objects;
`kGameModuleAbiVersion` is a guard that rejects mismatched modules, not a
cross-compiler ABI. Increment it on any incompatible module change. Never load
untrusted native modules; untrusted code belongs in the Lua sandbox
(MODDING.md).

Saved games, cooked files, the network protocol and demos are separate
compatibility domains, each with its own version, and each rejects versions it
does not support before reading further.

## Dependencies

Consumers need GLM headers and OpenSSL 3; windowed consumers also need the
GLFW and FreeType development packages (INTEGRATION.md). OpenGL is loaded at
run time, not linked. Everything else
(Jolt, ozz, RmlUi, Recast/Detour, ENet, Lua, Dear ImGui, meshoptimizer, glad)
is compiled into `libengine.a` and never appears in a public header.
`GameEngine::engine` carries the C++20 requirement.
