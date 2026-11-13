# Architecture

Current structure and the invariants that keep it honest. Milestone-level plans
live in [`.agents/engine-production-plan.md`](../.agents/engine-production-plan.md).

## Layers

```
core/        log, clock, frame clock, events, input state, asset paths,
             transforms, camera, scene           (no GLFW, no OpenGL)
ecs/         registry, component pools, systems  (depends on core only)
graphics/    gl loader, shader, texture, buffers, render commands, renderer
resources/   asset manager, TGA decoder
platform     window.cpp (GLFW), Application (loop + context ownership)
```

The split is enforced by the build rather than by convention:
`GAMEENGINE_HEADLESS=ON` omits `graphics/`, `platform/` and the application, and
CI fails if the resulting library references any GL or window symbol. Anything
that drifts into the wrong layer breaks that job.

## Lifecycle

`Application` owns the GLFW session, the single `Window`, the GL loader state and
the renderer.

Construction: logger, GLFW init, window creation (which makes its own context
current and applies vsync), loader, renderer, then loop configuration.

Destruction: derived-class resources first (their destructors run before
`~Application`), then renderer shutdown, then the window (which releases the
context), then the loader state, then GLFW termination.

Init failures throw. A loader or renderer failure is fatal rather than logged
and ignored, because continuing would issue GL calls through null entry points.

## Frame loop

```
poll events -> sample clock -> 0..8 fixed updates -> one interpolated render -> swap
```

Polling happens before the update so this frame's input is visible to this
frame's simulation. That ordering is asserted by a test against a harness that
mirrors the loop.

Suspension: a minimized window, or an unfocused one when configured, pauses the
clock, skips rendering, and does not replay the paused interval on resume.
`FrameClock` clamps elapsed time to 250 ms and discards backlog beyond eight
steps per frame, counted in `discardedSteps()`.

## Events and input

GLFW callbacks translate native codes into engine enums (`Key`, `MouseButton`)
at the boundary, so no game code references GLFW constants. Events are delivered
to one subscriber; input state is updated from the same callbacks.

`Input` is a window-owned value, not a global. It exposes both polling
(`isKeyDown`) and edges (`wasKeyPressed`), with edges cleared once per frame by
`newFrame()`. Focus loss resets held state, because a released key would
otherwise stay down forever.

## ECS

`ECSManager` is the only registry, and it is neither copyable nor movable because
every `Entity` handle stores its address.

`Entity` is index + generation + registry pointer. Destroying an entity bumps the
generation, so stale handles are rejected rather than aliasing a recycled slot.

Components live in `ComponentPool<T>`: a dense array with parallel slot and
generation arrays plus a sparse index. Removal is swap-and-pop and updates
exactly one index entry. Insertion constructs before recording, so a throwing
constructor leaves the pool unchanged.

Structural edits made during `updateSystems` are deferred into a queue and
applied at the end of the pass. The deferred payload is constructed exactly once
at enqueue time; the applier is a move-only type-erased callable because a
component may be move-only, which `std::function` cannot hold.

## Scene and transforms

`Transform`, `Hierarchy` and `Name` are ordinary ECS components, so a system
declared over `{Transform}` sees exactly the entities `Scene::createEntity`
creates.

Transform v2:
- Rotation is a quaternion; Euler setters are authoring conveniences.
- Position is double precision at the scene level (`glm::dvec3`).
- World matrices are cached. A transform is stale when its own local data
  changed or when the parent version it composed against is out of date.

The version check is what makes caching correct without walking descendants on
every mutation: bumping a parent's version invalidates its whole subtree in one
comparison. `Scene::updateTransforms()` collects stale transforms, orders them by
depth, and recomposes parents before children.

## Camera and the coordinate pipeline

Camera eye/target are double precision. Rendering is camera-relative (D-13): the
model matrix's translation is replaced by `worldPosition - cameraPosition`,
computed in double and only then narrowed to float. The view matrix is the
camera basis applied to that relative space.

`glm::lookAt` with the eye at the origin returns identity, so the view matrix is
built explicitly from forward/right/up. A test asserts a point six units ahead
has `clip.w == 6`; the identity form produced `w == 0` and drew nothing.

## Rendering

One forward path: `Shader`, `Texture2D`, `VertexBuffer`, `IndexBuffer`,
`VertexArray`, `RenderCommand`, and a stateless `Renderer` facade.
`Renderer::submit` binds, uploads matrices, and issues an indexed draw.

The GL loader is hand-written and resolves an explicit 3.3 core subset, so the
engine has no GL header dependency in its public API. Wrappers no-op with a
diagnostic if called before loading, and query `glGetError` after mutating calls
when error checking is enabled.

## Assets

Every load resolves against an explicit root (executable-relative `assets/`, or
`GAMEENGINE_ASSET_ROOT`). Absolute paths, `..` traversal, and symlink escapes are
rejected before a file is opened.

The TGA decoder is separate from file handling so it can be fuzzed from memory.
It validates every header field, cross-checks the declared pixel size against the
actual buffer, and refuses to allocate based on unvalidated dimensions.

Caches hold weak ownership and purge expired entries before enforcing their
capacity, so dead entries never cause a refusal.

## Diagnostics

`log.h` provides levels, streaming macros, a fatal abort, and per-line flushing.
Warning and error counts are queryable so tests can assert that a failure was
reported rather than swallowed.
