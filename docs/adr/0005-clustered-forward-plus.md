# ADR 0005: Clustered Forward+ with Depth Prepass

- **Status:** Accepted
- **Date:** 2026-11-13
- **Decision ID:** D-05

## Context

Competitive FPS targets benefit from hardware MSAA and straightforward alpha-blended transparency, while large architectural scenes require hundreds of dynamic point and spot lights without $O(\text{pixels} \times \text{lights})$ shading cost or G-buffer bandwidth bloat.

## Decision

Adopt **Clustered Forward+ with a Depth Prepass** as the primary M3 rendering pipeline:
1. **Depth Prepass** renders opaque and alpha-masked geometry depth-only to prime early-Z and feed SSAO.
2. **Compute Light Clustering** subdivides the view frustum into a 3D logarithmic-depth grid (`16 × 9 × 24`) and assigns active point/spot lights to clusters in a GPU compute pass (`cluster_cull.comp`).
3. **Forward+ PBR Pass** shades metallic-roughness + IBL + CSM sun shadows + local shadow atlas with `DepthFunc::Equal`/`LessEqual` and zero depth writes, supporting configurable MSAA.

## Consequences

- Scales cleanly to 256+ dynamic lights while preserving native MSAA and unified opaque/transparent material shading.
- Depth prepass directly enables SSAO without an extra geometry pass.
