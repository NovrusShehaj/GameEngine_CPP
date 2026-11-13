# ADR 0002: OpenGL 4.6 Core Profile at M3 and Drop macOS

- **Status:** Accepted
- **Date:** 2026-11-13
- **Decision ID:** D-02

## Context

M1 targeted OpenGL 3.3 Core so basic forward shaders could run on baseline software and desktop drivers. M3 introduces clustered forward+ light culling (compute shaders + SSBOs), direct state access (DSA), immutable buffer/texture storage, persistent-mapped ring buffers, `GL_KHR_debug` object/pass labels, and BC7/BC5 compressed textures. OpenGL 3.3 lacks compute shaders, SSBOs, DSA, and persistent mapping, while macOS freezes OpenGL at 4.1.

## Decision

Raise the context requirement at M3 to **OpenGL 4.6 Core Profile** behind `ge::rhi`, and drop macOS as a supported target. Supported platforms are Linux x86-64 and Windows x86-64 (including Mesa `llvmpipe` for deterministic headless/Xvfb CI testing).

## Consequences

- Every GPU buffer and texture uses immutable storage (`glNamedBufferStorage`, `glTextureStorage*`) and DSA entry points (`glCreate*`, `glNamed*`, `glBindTextureUnit`), eliminating bind-to-edit state hazards.
- Compute shaders (`#version 460 core`) execute light clustering and IBL precomputation directly on the GPU.
- macOS code paths (`__APPLE__` forward-compatibility hints and brew install notes) are removed.
