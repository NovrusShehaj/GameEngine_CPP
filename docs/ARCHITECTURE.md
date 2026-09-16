# Architecture (M1)

Overview of the scoped first milestone.

## Lifecycle

`Application` owns the GLFW session, the single `Window`, and the run loop.
Construction order is explicit: logger, GLFW init, window/context creation,
then loader initialization. Destruction runs in the reverse order:
scene/resources -> renderer -> window -> GLFW teardown.

## Timing and simulation

`FrameClock` provides bounded fixed-step simulation with interpolation:

- monotonic double-precision time
- maximum elapsed clamp (0.25 s)
- at most 8 fixed steps per rendered frame
- excess backlog is discarded and counted
- pause/resume does not replay missed time

## ECS

`ECSManager` is the single registry. `Entity` is a value handle carrying an
index and generation. Components live in type-erased pools; systems own
signatures and membership sets. Structural changes during iteration are
deferred to the end of a system pass.

## Scene, transforms and camera

A `Scene` binds ECS entities to `Transform` and hierarchy state. Parent/child
relationships reject cycles and self-parenting. `Camera` computes
view-projection from viewport parameters.

## Rendering

The supported renderer is the forward path implemented by:

- `gl_loader` (OpenGL entry points)
- `Shader`, `Texture2D`
- `VertexBuffer`, `IndexBuffer`, `VertexArray`
- `RenderCommand` and `Renderer`

The renderer consumes scene data and camera state; it does not own scenes.

Unsupported experimental code (deferred shading, SSR, PBR material,
post-processing, shadow maps) is excluded from the default build while it is
incomplete.

## Logging and validation

`log.h` provides leveled engine logging. Startup failures, GL loader errors,
shader/texture load failures, and wrapper misuse produce deterministic errors
instead of silent continuation.
