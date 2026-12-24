# ADR 0004: Replace Hand-Written GL Loader with Generated glad

- **Status:** Accepted
- **Date:** 2026-11-13
- **Decision ID:** D-04

## Context

M1's `gl_loader.cpp` manually declared ~45 OpenGL 3.3 entry points. M3 requires hundreds of OpenGL 4.6 Core, DSA, compute, query, sync, compressed texture, and `GL_KHR_debug` entry points. Maintaining function-pointer boilerplate by hand does not scale and risks signature mismatches.

## Decision

Generate a C OpenGL 4.6 Core loader via `glad` (`Dav1dde/glad` `v0.1.36`) covering `gl=4.6` Core plus `GL_KHR_debug`, `GL_EXT_texture_compression_s3tc`, `GL_ARB_texture_compression_bptc`, `GL_ARB_texture_compression_rgtc`, and `GL_EXT_texture_filter_anisotropic`. Commit the generated `glad.h`, `glad.c`, and `khrplatform.h` privately under `engine/src/rhi/gl46/glad/` so builds require no Python packages on CI or consumer machines and no GL symbols leak into public headers.

## Consequences

- `gl_loader.h`, `gl_loader.cpp`, and `gl_enums.h` are deleted.
- `gladLoadGLLoader` resolves the full OpenGL 4.6 Core + extension table inside `rhi/gl46`.
