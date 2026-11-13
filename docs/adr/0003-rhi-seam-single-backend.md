# ADR 0003: Thin RHI Seam with Single OpenGL 4.6 Backend

- **Status:** Accepted
- **Date:** 2026-11-13
- **Decision ID:** D-03

## Context

Supporting two graphics APIs simultaneously during M3–M7 would double backend engineering and validation cost. However, letting raw OpenGL headers and symbols leak into `render/`, `resources/`, `tools/`, or `games/` makes a future Vulkan backend (M8-07) an engine-wide rewrite and prevents fast CPU-only mock testing.

## Decision

Introduce `ge::rhi` (`IDevice`, `IBuffer`, `ITexture`, `ISampler`, `IShaderProgram`, `IPipeline`, `IFramebuffer`, `ITimerQuery`, `ICommandList`) as the sole graphics abstraction. Implement one production GPU backend (`rhi/gl46`) plus an in-memory deterministic `MockDevice` for CPU unit tests. Replace all legacy M1 wrappers (`Shader`, `Texture2D`, `VertexBuffer`, `IndexBuffer`, `VertexArray`, `RenderCommand`, `gl_loader`).

## Consequences

- No OpenGL header (`<GL/...>`, `glad.h`) may be included outside `engine/src/rhi/gl46/`.
- No `gl*` or `glad_*` symbol may be referenced by any compiled object outside `rhi/gl46`; enforced by an automated symbol & include-graph test.
- `GLFW_INCLUDE_NONE` is defined at every GLFW inclusion boundary so platform code never pulls in `<GL/gl.h>`.
