# M1–M8 Remaining Implementation and Verification Plan

- **Created:** 2026-11-15
- **Repository baseline inspected:** `dd49add` (`M8: update README, CI workflow, and benchmark integration`), plus the completed local M6 soak artifacts.
- **Scope:** finish the incomplete and partially completed work in M1–M8, then qualify the resulting engine and both capstones on supported platforms.
- **Source:** [original production plan](engine-production-plan.md), the user's per-milestone corrections, and the local artifacts linked below.
- **Relationship to the original:** this is the forward execution plan for remaining work. The original document remains the design/history record. Where its completion labels conflict with this document, use the corrected status here. No implementation or validation is claimed merely because this plan exists.

## 1. Corrected starting point

M2 remains incomplete; M5 and M7 are partial at the runtime/capstone level. M1, M3, M4 and M6 have locally implemented systems but lack complete external/current-build verification. Much of Linux shipping exists in M8, but its milestone exit gates remain open.

| Milestone | Implementation at the start of this plan | Verification still required |
| --- | --- | --- |
| M1 Foundation | Essentially implemented; three live integration coverage gaps remain | Hosted CI URLs; Windows MSVC Debug/Release; full current compiler/sanitizer matrix; live coverage for M1-01, M1-10, M1-11 |
| M2 Core for scale | M2-01, M2-05 and M2-06 implemented locally; six packages partial; M2-08 not started | Production integration, complete concurrency/leak checks, reference-machine benchmarks, CI |
| M3 Renderer v1 | M3-01…M3-10 implemented and locally tested | Current-tree correctness/soak evidence, ≥144 fps at 1080p on the reference machine, hosted CI |
| M4 Asset pipeline/editor | M4-01…M4-07 implemented; four historical local exit-gate passes | Current-core compiler/editor/Blender/fuzz reruns, Windows, hosted CI |
| M5 Gameplay runtime | M5-01/02/03/08/09 implemented locally; M5-04 has a cooked format, cooker, loader and runtime builders (R5-01) but no authored clips or Capstone A migration; M5-05/06/07 partial | Authored animation clips and Capstone A migration, sound-device output, rendered effects/UI, Capstone 0 and its timing/soak/latency gates |
| M6 Networking/Capstone A | M6-01…M6-09 implemented; playable rendered network game | Traceable current-build soak, strict tick/client performance gates, Windows and hosted CI |
| M7 Open world/Capstone B | Headless M7-01…M7-11 subsystem implementations exist; milestone **In progress** | Content/cooker/editor integration, a playable client, real GPU/VRAM/frame/population evidence, Windows and CI |
| M8 Ship quality | Substantial Linux implementation and local evidence; platform/product coverage partial | Both capstones packaged on Linux/Windows, Windows crash path, hardware/accessibility/security coverage, newcomer review and a defect tracker |

### Corrections applied explicitly

1. **M5-04, M5-05, M5-06 and M5-07 are Partial**, not Completed. Their missing runtime/output work is planned below. The M5 milestone remains In progress.
2. **M7 remains In progress.** Code-complete headless subsystem implementations do not mean that the authored world, playable client, or GPU gates are complete.
3. **M6 soak success requires a finished report.** The user's 80,406 s snapshot was unfinished and must not be credited. At preparation time, [the report](../evidence/m6-soak-24h.json) had advanced to `ok: true`, `running: false`, `elapsed_seconds: 86400.3`, 258 completed matches, and RSS drift −2,944 KiB against its 4,096 KiB limit. This is a completed local run, not fresh validation of the changed core: the JSON does not identify a source commit/build hash and the executable predates the continuation changes. Preserve this success as historical evidence; R6-02 obtains traceable current-build evidence. The report's 115.69 ms maximum tick also does **not** close the separate <2 ms tick gate.
4. **M8 implementation labels do not close exit gates.** Linux functionality is credited; Windows, both-capstone packaging, newcomer review, CI and defect closure remain separate requirements.
5. **Historical matrices stay historical.** R1-03, R3-01 and R4-01/02 repeat the full relevant matrix on the changed core. Passing a focused sanitizer suite is not a full-engine sanitizer result.
6. **M1's 3.3 context fix is historical.** The current renderer deliberately requires OpenGL 4.6 under D-02. Tests must exercise the current contract; do not downgrade it to 3.3 to reproduce the old milestone wording.
7. **Vulkan stays Deferred.** Its absence is recorded, but optional Vulkan implementation is not a newly invented prerequisite for the existing OpenGL capstone release gates.

### Evidence carried forward, with limits

| Evidence | What it establishes | What it does not establish |
| --- | --- | --- |
| [M2 continuation](../evidence/m2-continuation/README.md) and its source hashes | GCC Release 19/19 CTest tests, 514 CPU/20 real-GL/31 network cases; headless 12/12 tests, 403 CPU/31 network cases; 24 focused core sanitizer cases | A full GCC/Clang Debug/Release/ASan/TSan/MSVC matrix on a future candidate |
| [M2 benchmark](../evidence/m2-continuation/benchmarks.json) | 1M entities × 3 components: 3.813 ms; 100k create/destroy: 6.739 ms, zero allocations after warm-up | The unchosen reference-machine gate, allocation-free legacy system membership, or demo-shutdown leak freedom |
| Original plan §8.4 | Sponza/10k-instance/256-light golden checks, 600 s with zero GL debug errors, GL boundary isolation; P520 50.9 fps | ≥144 fps on the required desktop reference machine; current-core soak coverage |
| Original plan §8.5 | Bit-identical editor round trip, 0.056 s texture iteration, 0.619 s cold Sponza pak load, 13 loaders × 601 s/205.8M executions | Current-core fuzz coverage, Windows or hosted results |
| Original plan §8.7 and [M6 evidence index](../evidence/README.md) | Full impaired matches, 10/10 convergence, 30.4 kbit/s worst downstream at 64 Hz, one CPU-hour protocol fuzzing | Current source identity for every run, <2 ms maximum server tick, or ≥240 fps; historical match maximum was 5.35 ms and client result was 166 fps on P520 |
| Original plan §8.8 | Headless capture/population/save tests; 2-hour/432,000-frame drive, peak RSS 16.8 MiB, slope −0.056 bytes/frame | Rendered city geometry, actual GPU residency, or a playable Capstone B |
| [M8 evidence index](../evidence/m8/README.md) | Clean-Arch Linux package execution, Linux symbolication, two low-end GPU presets, local security/fuzz work | Oldest-supported Linux, Windows, high-end/Deck hardware, independent review or release readiness |

These are baselines to preserve, not tasks to reimplement. Planning inspection did not rerun these workloads.

## 2. Completion rules and evidence contract

Use two status fields rather than a single ambiguous Completed label:

- **Implementation:** Not started → Partial → Implemented; Deferred requires a reason and scope decision.
- **Validation:** Not run → Local pass or Failed → Verified. Local pass names the exact workload and artifact. Verified requires the task's platform, runtime and evidence criteria, including CI where specified.

Every remaining task below begins **Open**. Existing subsystem implementation is credited in section 1 and in package tables; this does not mark follow-up work done. A milestone becomes Verified only when all of its non-deferred tasks and its original exit gates are satisfied.

For each task/PR, record: task ID, implementation status, validation status, owner, dependencies, commit SHA, changes, failing-first regression where applicable, commands, outputs, evidence links and remaining risks. Do not replace missing measurements with estimates, silent skips, disabled assertions, mocked drivers or empty workloads. A necessary unsupported test is Open, not Passed.

Evidence should live under `docs/evidence/completion/<candidate-sha>/<task-id>/` with a manifest containing:

- Source SHA, dirty-tree patch/hash when applicable, executable/build ID and package hash; dependency lock/SBOM hash.
- Compiler/linker versions, configuration and flags, OS/kernel, CPU/GPU/driver, resolution/preset, power/governor settings and workload/content identity.
- Exact invocation, seeds, start/end time, wall time and measured process CPU time where relevant, exit status, test/skipped counts, sanitizer settings and raw output.
- Numeric gate results, failure artifacts, hosted CI URLs and self-hosted hardware job URLs, with retained logs downloadable independently of expiring CI artifacts.

Keep old evidence immutable. Start a new candidate directory after relevant code changes. A final release record must refer to the tested source/package; an unrelated earlier green run cannot qualify it. Documentation-only changes may reuse results when the manifest identifies the tested code tree and explains the difference.

## 3. Shared prerequisites and execution order

| ID | Remaining deliverable | Acceptance and dependencies |
| --- | --- | --- |
| R0-01 | Establish candidate manifests and a crash/data-loss defect register | Capture the current baseline and import known gaps/findings. Each defect has severity, affected builds, reproduction, owner, disposition and fixing/regression evidence. A tracked Markdown register can precede hosted issues. An empty/untriaged tracker is not proof of no defects. No dependency. |
| R0-02 | Select and document performance/hardware targets | Record one primary CPU/GPU reference configuration, a server configuration with separate client load, a low-end/high-end machine and an actual Steam Deck. The old proposed 6-core/GTX 1660 or RX 580/16 GB class is a candidate, not an already selected machine. Record access/runner availability and measurement protocol before tuning. Missing access leaves affected gates Open. |
| R0-03 | Define supported release platforms | Name the oldest supported Linux distro/glibc floor, supported Windows version/MSVC toolset and supported architecture. Pin build images/toolchains and document the compatibility policy. Use actual deployment targets, not this host's newer glibc, to choose the floor. |
| R0-04 | Standardize gate semantics | Freeze warm-up periods, sampling, units, FPS/frame/tick definitions, allocation instrumentation, memory slope tolerances and input-latency methodology. Preserve the original numeric thresholds in section 12. Save raw samples; maxima cannot be replaced by percentiles. Depends on R0-02. |

### Ordered work streams

| Stage | Tasks | Finish condition |
| --- | --- | --- |
| A — Establish truthful baseline | R0-01…04; R1-01…04; inspect completed soak in R6-02 | First current hosted/Linux/Windows baseline, named hardware/support targets and explicit failures; never call a red baseline green |
| B — Complete core contracts | R2-01/02, R2-06/07, then R2-03/04/05/08/09/10/11 | Module boundaries, allocator adoption, jobs, diagnostics, config/VFS and test/performance CI integrated; rerun affected M1 checks per change |
| C — Complete runtime vertical slice | R5-01…06; rerun R3-01 and R4-01/02 after core changes | Capstone 0 demonstrates real animation, audio, rendered UI/effects and meets its gates |
| D — Requalify renderer/assets/FPS | R3-02; R4-03; R6-01…04 | Current M3/M4/M6 gates close on the named hardware/platforms |
| E — Build the authored open world | R7-01…10 | Packaged-development Capstone B is playable; authored streaming/rendering/population/save and GPU gates pass |
| F — Qualify shipping | R8-01…10; final matrix in section 12 | Both products pass on clean supported Linux/Windows and all release blockers are resolved |

Documentation, Windows bring-up, security review and hardware scheduling can proceed alongside implementation when their stated inputs are available. This is a dependency plan, not a request to launch additional agents. Shared-core changes invalidate affected later results and must be requalified before Stage F.

Do not estimate a completion date from the old milestone labels. Estimate each bounded PR after its dependencies, content scope and hardware access are known; the authored M7 world remains the largest scope risk.

## 4. M1 — Finish coverage and current-platform verification

Retain the implemented lifecycle, event ordering, scene/ECS, component exception safety, registry ownership, GL reporting, input, asset limits, packaging, warning flags, fuzz harnesses and consumer tests.

| ID / original scope | Remaining implementation or validation | Acceptance criteria |
| --- | --- | --- |
| R1-01 / M1-01, M1-10, M1-11, M1-15 | Extend `tests/gl_context_tests.cpp`, lifecycle/window tests and the real `Application` startup path. Exercise context-current-before-vsync, framebuffer resize delivery through the live window into viewport/camera, and renderer initialization failure through an Application instance. Add a narrowly scoped failure-injection seam if necessary. | Tests fail when the relevant ordering/routing/failure propagation is broken. Current-context and GLFW-error checks use a real driver; do not pretend GLFW exposes a portable swap-interval getter. Exercise 100 create/run/close cycles and partial-init cleanup. A real HiDPI run demonstrates framebuffer/window-size differences; boundary mocks remain supplemental. |
| R1-02 / M1-18 | Add a foundation MSVC Debug/Release matrix to `.github/workflows/ci.yml` or a reusable equivalent required by it. Existing `network.yml`/`shipping.yml` Windows jobs do not substitute for the foundation matrix. | Clean Windows builds with `/WX`, CPU tests, headless tests, installed/source consumers and Windows console paths. Real-GL tests run on a GL 4.6-capable Windows runner if hosted hardware cannot provide it; unavailable GL is an open gate. Record Windows run URLs. Depends on R0-03. |
| R1-03 / M1-14…19 | Repeat the full current matrix: GCC and Clang Debug/Release, ASan+UBSan+LSan, headless, real GL/llvmpipe, full format/tidy, install and `add_subdirectory` consumers. Repair CI failures instead of lowering checks. | All required jobs execute and retain evidence; pinned format tooling; no blanket `\|\| true`, skip-to-pass or missing-tool fallbacks. Restore any boundary invalidated by the M2 split. Cross-link R4's editor/Blender/fuzz results. Depends on R1-01/02 for M1 closure. |
| R1-04 / M1-16, M1-20 | Validate the relocated SDK and reconcile README, INTEGRATION, API baseline and this status record. | Clean consumers work from docs alone, public `.h`/`.inl` headers compile in isolation, dependencies and configuration variants are exported correctly, no private headers leak into the install. Public API removals require the declared version/migration policy rather than baseline deletion. Depends on R1-03; repeat after R2 changes. |

M1 closure requires all seven original gates, including live evidence for the three previously boundary-only fixes, hosted results and MSVC execution. Its old 93-case totals are historical, not a target test count.

## 5. M2 — Complete the production foundation

### Corrected package ledger

| Original ID | Implementation baseline | Remaining tasks |
| --- | --- | --- |
| M2-01 | Implemented locally: C++20, pins, dead-stub deletion | Preserve under R1/R2 validation |
| M2-02 | Partial: headless exists; one production `engine` target | R2-01, R2-02 |
| M2-03 | Partial: allocator APIs/budgets/reporting exist; runtime adoption absent | R2-03 |
| M2-04 | Partial: jobs/graphs/main queue exist; no stealing; focused TSan only | R2-04, R2-05 |
| M2-05 | Implemented locally: ECS v2 | Preserve behavior and full-size gates in R2-09…11 |
| M2-06 | Implemented locally: transforms v2 | Preserve hierarchy, precision and rebase tests throughout |
| M2-07 | Partial: logger/crash handler; missing sinks/assert levels/Tracy | R2-06 |
| M2-08 | Not started: shared typed config/console | R2-07 |
| M2-09 | Partial: pak, cooked formats and reflection exist; no general VFS | R2-08 |
| M2-10 | Partial: benchmarks/reports/checker exist; no Catch2 or base/head CI | R2-09, R2-10 |

### R2-01 — Split production modules without breaking the SDK

**Touchpoints:** root/engine CMake, `cmake/Dependencies.cmake`, `cmake/GameEngineConfig.cmake.in`, public headers, consumers. **Depends on:** R0-01 and a recorded R1 baseline.

Create real production targets for core, platform, ECS, scene, assets, RHI/backend, render, physics, animation, audio, net, AI, UI and gameplay as applicable to the implemented tree. Retain `GameEngine::engine` as the supported aggregate facade; the focused test-only core target is not completion of this work. Export required component targets/dependencies consistently for static builds and install consumers.

Write the allowed dependency DAG before moving sources. Core has no graphics/window/middleware dependency; platform and ECS build on core. Keep GL exclusively in `rhi/gl46`. Move audio/render/game presentation bridges upward so simulation modules do not acquire window/audio-device/render dependencies. Keep pure mixing/data facilities separable from device backends and headless linkage. Resolve cycles through interfaces/events at the appropriate layer, not broad include exceptions.

**Accept:** module-only builds and aggregate builds pass Debug/Release and headless; dependency exports survive relocation; public API/ODR checks and both consumer modes pass; existing CPU/GL/network behavior remains intact.

### R2-02 — Enforce the include and link dependency graph

**Depends on:** R2-01. Add an include/target graph checker and required CI job. Check public, private and generated includes plus link edges; maintain narrow, reviewed vendor exceptions. Detect direct and transitive prohibited paths. Add deliberate failing fixtures for core→render, simulation→window/audio-device and non-backend GL access.

**Accept:** the checker rejects those fixtures, passes the production DAG, and headless linkage has no GL/GLFW/audio-device symbols. A directory rename alone cannot evade it.

### R2-03 — Adopt allocators and prove shutdown cleanup

**Touchpoints:** `core/memory.*`, ECS pools, asset jobs/caches, rendering scratch, world streaming, audio/physics adapters and application teardown. **Depends on:** R2-01; file-backed budget configuration integrates after R2-07/08.

Inventory allocations and ownership by subsystem. Integrate tagged general allocators, frame arenas and pools where lifetimes fit; preserve component stability/exception contracts and alignment. Set measurable per-system budgets. Integrate middleware allocation hooks where supported and list any untracked allocations explicitly; the report must expose coverage rather than implying all process allocations are tagged.

Define frame-arena reset barriers after jobs/render consumers finish. Tear down worlds, outstanding jobs/assets, GPU resources and audio before reporting leaks. Handle normal exit and failed initialization. Include a deliberately leaked tracked allocation and a deliberate budget overrun in negative tests.

**Accept:** zero tracked live blocks at completed demo shutdown (repeat for Capstone 0 once R5-05 exists), ASan/LSan clean with documented third-party treatment, budget violations reported correctly, no use-after-reset under asynchronous load, and the 100k warmed-up churn allocation gate preserved. A clean report before subsystem teardown or with most storage untracked does not close this task.

### R2-04 — Implement work stealing and integrate queue ownership

**Touchpoints:** `core/job_system.*`, `ecs/scheduler.*`, async assets/streaming and main-loop queue drain. **Depends on:** R2-01.

Add worker-local queues and stealing, or adopt a pinned compatible implementation through the existing engine API after an ADR. Preserve nested-dispatch progress, exception propagation, graph dependencies and serial fallback. Specify cancellation, shutdown, outstanding-task accounting, main-thread affinity and what calls are allowed from worker callbacks. Verify the main-thread queue is drained by the actual application, not just tests.

**Accept:** dependency diamonds, nested/saturated pools, concurrent producers/dispatchers, cancellation, exceptions, enqueue failures and shutdown-under-load complete without deadlock or lost work. Serial/parallel ECS results match; jobs that require the main thread never execute on workers; benchmark artifacts show dispatch/throughput behavior without an unexplained >10% regression.

### R2-05 — Expand TSan beyond the focused core suite

**Depends on:** R2-03/04 and the relevant integration modules. Add an instrumented full headless engine workload covering ECS scheduling, physics tasks, async asset/pak loading, world cell turnover, network server/client queues, logging/config reads and audio mixing with a recording/null device. Exercise windowed engine-side preparation/finalization where supported.

Instrument the actual linked code, including relevant vendored concurrency where buildable. Separate unsupported graphics-driver instrumentation from engine-code coverage; any exclusion needs an explicit reason and leaves its claim unproven. Do not advertise whole-engine race freedom based only on `tests/core`.

**Accept:** required CI TSan job(s) execute integration workloads, report zero unsuppressed engine races, enforce deadlock/time limits and retain coverage/exclusions and hosted URLs.

### R2-06 — Finish diagnostics

**Touchpoints:** logger/assert APIs, `diagnostics`, application/game loops, profiler integration. **Depends on:** R2-01; use the file adapter from R2-08 when ready.

Implement multiple named console/file/editor sinks with documented thread safety, listener lifetime, bounded buffering/flush behavior and safe reentrancy. Add assert tiers with explicit Debug/Release behavior; recoverable input validation must not disappear in Release and disabled assertions must not be relied on for side effects. Pin/integrate Tracy zones across frame, jobs, physics, animation, rendering, asset loading and streaming; provide a no-profiler build.

**Accept:** concurrent logging and sink removal tests pass TSan, file output flushes at controlled shutdown, the assertion configuration matrix passes, representative frame captures show real subsystem zones, and disabled profiling preserves headless/build behavior.

### R2-07 — Implement shared typed cvars, console and config

**Touchpoints:** new core config/cvar/console interfaces and implementations, game/editor/server settings adapters. **Depends on:** R2-01. Parsing/registry tests can start before VFS; persistent I/O uses R2-08.

Support named bool/integer/float/string values, defaults, bounds/validators, descriptions, read-only/developer flags and safe callbacks. Define precedence as **defaults → config files → command-line overrides**; explicit runtime console changes then take effect under a documented persistence policy. Reject unknown names, trailing numeric junk, nonfinite values and invalid combinations transactionally. Define main-thread/worker access and remote-console authority boundaries.

Provide a shared command parser/registry used by editor/local game console and the server; do not expose privileged commands merely because a client can name them. Migrate duplicate settings without dropping old files or silently changing values; include versioned migration and error messages.

**Accept:** precedence, round trips, invalid-input rollback, readonly permissions and concurrent reads are tested; settings work from the real binaries; the next startup loads persisted values according to the same precedence rules.

### R2-08 — Implement VFS and migrate file access

**Touchpoints:** new core file interfaces, platform filesystem adapter, asset pak adapter, cooker/editor/runtime paths, saves/config/mod/crash file call sites. **Depends on:** R2-01. Integrates with R2-07.

Implement named mounts for loose directories and pak archives, ordered overlays, read-only/writable policies, canonical paths and bounded reads. Keep the pak adapter in the assets layer so core does not depend on assets. Define traversal/symlink handling, collision/case behavior across Linux/Windows, mount lifetime, async cancellation and atomic writes. Preserve GUID/cache/hot-reload and source-parser isolation contracts.

Route engine-controlled application file access through these interfaces; inventory each remaining direct call. Middleware/OS file handles, build tools and async-signal-safe crash writing may need explicit adapters/exemptions with ownership and rationale, not an untracked blanket exemption. Crash paths must not call a locking/allocating VFS from a signal handler.

**Accept:** loose/pak overlays produce identical reads; traversal, corrupt archives, missing files, simultaneous unmount/read and failed writes are safe. Editor/cooker/cache/runtime/save/config flows work through the VFS. A lint/inventory check detects unauthorized direct file access. Existing reflection/version upgrades remain intact.

### R2-09 — Migrate tests to Catch2

**Touchpoints:** `tests/testing_framework.h`, test mains/sources, CMake and dependency pins. **Depends on:** stable module interfaces from R2-01; may proceed separately from runtime integration.

Pin Catch2 and migrate CPU, GL, network and core sanitizer entry points while preserving fixtures, labels and failure behavior. Preserve legitimate filtering; a requested filter with no matching cases must fail. Audit assertions in worker callbacks because test-framework assertions may need to be marshalled to the owning test thread. Record a before/after case mapping; do not hide dropped cases behind a lower green total.

**Accept:** equivalent tests run on the matrix; intentional CHECK/REQUIRE failures, unexpected exceptions and empty-filter runs fail CTest; headless/GL isolation and sanitizer coverage remain enabled.

### R2-10 — Add reliable base/head performance CI

**Touchpoints:** `benchmarks/`, `scripts/check_benchmarks.py`, new workflow/runner configuration. **Depends on:** R0-02/04 and R2-01; final baseline follows R2-03/04.

Build base and head SHAs using the same controlled runner, compiler/flags, workload and dataset. Save both JSON reports and source/binary identities per commit. Preserve full-size iteration/churn gates and aligned-allocation accounting. Bootstrap the first baseline explicitly; missing or incompatible workloads cannot silently pass. Use repeated measurements and a documented noise protocol; keep the agreed **>10% regression failure** rather than weakening it after a red run.

**Accept:** an injected slowdown over 10%, new allocations, removed workload, failed gate or invalid report fails CI. Normal base/head results are retained with a job URL. The reference-machine run also meets <5 ms iteration and zero warmed-up churn allocations. Local self-comparison is not regression evidence.

### R2-11 — Close M2 and rerun affected earlier gates

**Depends on:** R2-02…10 and R1-01…04. Run the full M2 gate set on the selected machine/current candidate; verify module/SDK consumers, ECS/transforms, headless symbols, engine integration TSan, demo teardown and benchmarks. Rerun downstream GL, editor, asset and network regressions before marking the foundation stable. Record any remaining unsupported configurations as Open.

## 6. M3 — Requalify the renderer and close the performance gate

All ten renderer packages are implemented locally. Preserve the RHI/GL 4.6 boundary, shader permutations/reflection/hot reload, PBR/glTF/KTX2, frame graph, clustered lighting/shadows, IBL/post/AA, extracted render world, tools and golden/performance infrastructure.

| ID | Remaining work | Acceptance and dependencies |
| --- | --- | --- |
| R3-01 | Repeat renderer correctness and soak evidence after core integration | On the current candidate, pass Sponza and 10k-instance/256-light/sun-shadow golden scenes, shader hot reload and GL isolation; run 600 s with zero GL debug errors. Execute Linux compiler/sanitizer/llvmpipe coverage and real-driver Windows coverage. Retain images, driver/build identity and hosted URLs. Depends on affected R2 changes and R1 platform jobs. |
| R3-02 | Measure and, if necessary, optimize the Sponza reference workload | Use the named reference GPU at 1920×1080, fixed content, documented quality, warm-up and presentation settings. Require ≥144 fps according to the frozen protocol. Preserve all scene features; do not lower quality, remove lights or change the scene to obtain a pass. Capture CPU/GPU timings to locate misses, make bounded fixes and repeat R3-01 plus base/head measurements. Depends on R0-02/04 and R3-01. |

The historical P520 result of 50.9 fps is useful profiling context, not a hardware substitution. Three historical local gates do not close a new candidate without the relevant reruns.

## 7. M4 — Refresh editor, asset and fuzz evidence

Retain all seven implemented packages: GUID database, deterministic cooker, async handles/paks/hot reload, scene/prefab serialization, editor, Blender authoring and loader fuzzing.

| ID | Remaining work | Acceptance and dependencies |
| --- | --- | --- |
| R4-01 | Repeat end-to-end authoring and runtime iteration on the current core | Build a level entirely in `geeditor`, save/open/save byte-identically; exercise windowed picking/gizmos/undo/play and headless automation; edit a texture through cook/cache/runtime to displayed pixels in <2 s; measure cold Sponza pak load <3 s under a documented cold-cache protocol. Rerun the Blender add-on inside the pinned Blender/bpy environment. Run supported Linux and Windows variants. Depends on R1 jobs and R2 allocator/job/VFS changes. |
| R4-02 | Refresh and extend the loader fuzz campaign | Inventory every runtime/cooked loader and source importer; include the historical 13 and later shipping/mod targets rather than freezing coverage to an old count. Seed valid assets plus invalid size/version/reference/range cases. Run ASan/UBSan/LSan with at least **600 measured CPU-seconds per loader**, not merely 600 wall seconds while sharing cores. Persist seeds, coverage, executions, CPU/wall times and failure artifacts. Fix findings with regressions and rerun the affected budget on the fix. New animation/HLOD/nav formats join this inventory as introduced. Depends on affected parser/core changes. |
| R4-03 | Record current hosted editor/Blender/fuzz and Windows evidence | Make required PR smoke budgets and nightly/full budgets explicit; missing Blender/GL/sanitizer tools fail the required job. Preserve the source-parser-only-in-cooker boundary, clean install consumers and API checks. Link successful runs to the candidate. Depends on R4-01/02 and R1-02/03. |

The 0.056 s, 0.619 s and 205.8M execution figures remain historical baselines. A new implementation that changes I/O or scheduling must produce its own evidence.

## 8. M5 — Finish runtime integration and Capstone 0

### Corrected package table

| Original package | Starting implementation state | Required follow-up |
| --- | --- | --- |
| M5-01 Physics/Jolt | Implemented locally | Preserve fixed-step, collision/query and determinism tests through the new core/platform matrix |
| M5-02 Character controller | Implemented locally | Preserve step/slope/crouch/jump and network prediction behavior |
| M5-03 Input v2 | Implemented locally | Preserve action/context/rebind/gamepad behavior; validate the integrated input-to-render path |
| M5-04 Animation | **Partial** (format, cooker, loader and runtime builders landed in R5-01; authored clips and Capstone A migration open) | R5-01 remainder: authored first-person/third-person clips, Capstone A's move off the procedural rig, and the cooked path in the measured fuzz campaign |
| M5-05 Audio | **Partial** | R5-02: miniaudio device backend and real audible output |
| M5-06 Effects | **Partial** | R5-03: tests asserting real GPU rendered output |
| M5-07 UI | **Partial** | R5-04: RmlUi lifecycle/system/fonts/data binding and rendered game UI |
| M5-08 Gameplay framework | Implemented locally | Use it in Capstone 0 and retain module/save/network behavior |
| M5-09 Save system | Implemented locally | Preserve version/migration behavior; semantic/durability hardening also tracked in R8-07 |

### R5-01 — Cook, load and play animation assets

**Touchpoints:** `animation/`, cooked format registry, `tools/gecook`, importer boundary, `AssetSystem`, Capstone A rig/pose code. **Depends on:** stable R2-08 asset I/O contracts; can prototype formats earlier.

Define versioned skeleton/clip payloads, stable joint identity, bind-pose/track limits, hashes and compatibility rules. Keep source import offline. Validate joint parents/cycles, indices, finite transforms, key times/durations, event bounds and skeleton/clip compatibility before publishing runtime handles. Integrate async loading/cache lifetime and `AnimationPlayer` state/blending/root motion/events/IK.

Author licensed/original first-person arms and third-person clips; migrate Capstone A from its procedural visual rig. Preserve authoritative collision/lag-compensated pose determinism: do not let visual animation introduce platform-dependent hitboxes. Specify shared pose sampling or an explicit authoritative mapping and replay it in tests.

**Accept:** cooker→pak→runtime tests, malformed-version/range rejection and fuzz targets pass; the real client visibly animates both viewpoints; save/reload, transitions/events and network hitbox/prediction/replay tests remain correct.

### R5-02 — Implement and exercise the audio device backend

**Touchpoints:** `audio/audio.*`, miniaudio integration, startup/shutdown and asset streaming. **Depends on:** R2-03/04 ownership and jobs; use VFS/cooked audio via R2-08.

Implement a miniaudio playback backend with device enumeration/selection, negotiated format/sample rate, a bounded mixer callback, underrun reporting and device-change/failure handling. Keep callback work free of blocking file I/O and avoid unbounded allocation/locks. Retain explicit null/recording backends for tests/headless; device initialization failure must be reported, not counted as playback success.

**Accept:** real Linux and Windows sound-device runs play identifiable footsteps, weapon, music and vehicle test cues; retain device identity, callback/underrun telemetry and loopback or external audio capture/listening results. Exercise mute/buses/attenuation/occlusion, disconnect/reconnect and teardown. Headless binaries still link without audio-device dependencies; recording tests alone do not close this task.

### R5-03 — Prove GPU particle/effects output

**Touchpoints:** `render/particles.*`, `render/effects.*`, shaders and GL regression scenes. **Depends on:** R3-01 and the current core.

Build deterministic real-GL scenes for emitted particles, indirect/compute updates, projected decals, tracers and muzzle flashes. Assert framebuffer changes/expected regions or tolerant golden outputs over time, depth/occlusion behavior, particle lifetime/reset and bounded resources. Verify shader dispatches actually reach drawn pixels rather than only checking mock commands or CPU state.

**Accept:** disabling the particle compute/draw path makes a test fail; llvmpipe and supported real drivers pass with no GL debug errors; stress/reset paths pass sanitizer/resource checks. Include reduced-flash settings in R8-05.

### R5-04 — Make RmlUi a working game UI

**Touchpoints:** `ui/game_ui.*`, `ui/rmlui_render_interface.*`, cooked font/document assets and Capstone A HUD. **Depends on:** R2 config/VFS, R3-01; audio controls integrate with R5-02.

Implement explicit shared RmlUi initialization/shutdown ownership, system/file interfaces, unique context lifecycle, licensed cooked/package font assets and real data models. Fix device/context resource ownership and repeated create/destroy behavior. Bind HUD state, menus, graphics/audio/input settings, localization and gameplay callbacks; route focus, text, pointer, keyboard and gamepad events correctly.

Migrate the game HUD/menu from Dear ImGui to RmlUi while retaining ImGui for developer tooling. Preserve existing accessibility/rebinding/localization behavior and test long translated strings and UI scaling.

**Accept:** real-GL screenshots/pixel checks show fonts and live state; scripted input changes actual gameplay/settings; no duplicate/global context leak on recreation; packaged fonts/documents resolve through VFS; Linux/Windows navigation and lifecycle tests pass. State-only UI tests cannot close the task.

### R5-05 — Author and wire Capstone 0

**Proposed product location:** `games/capstone_range/` and cooked content built through `gecook`. **Depends on:** R5-01…04 plus the existing physics/input/gameplay/save systems.

Create an original single-player shooting range with a playable character, **three weapons, at least three moving targets**, physics props, footsteps and weapon audio, animated arms/body where applicable, visible effects, HUD, pause and settings menus connected to `GameMode`. Make the authored level available through a documented executable/launch command and package/install it as the runtime validation slice.

**Accept:** a scripted playthrough moves, shoots each weapon, hits targets, interacts with props, pauses/resumes, changes input/audio/video settings and save/loads without world inconsistency. Human play confirms visible animation/UI and audible cues. It must exercise the integrated engine rather than substitute bespoke test-only implementations.

### R5-06 — Measure Capstone 0's exit gates

**Depends on:** R0-02/04, R2-03/05 and R5-05. Run at least 30 minutes on the selected reference machine with the complete scene and instrumentation: no leaks and **no measured frame over 16 ms** under the documented gameplay protocol. Report maxima and raw samples, not just averages.

Instrument input receipt, fixed-step consumption, rendering and presentation, then measure mouse-to-photon with a documented high-speed camera/photodiode or equivalent hardware method. Separate display/device latency from **engine-added latency ≤1 frame**; software timestamps alone cannot establish photon timing. Record refresh rate, sync settings and measurement uncertainty.

**Accept:** complete soak and hardware latency artifacts pass on the frozen candidate; defects reproduce in shorter regression workloads. If hardware is unavailable, the gate remains Open.

## 9. M6 — Qualify Capstone A on the current engine

Preserve all nine implemented packages and the playable rendered 5v5 slice. Do not replace the existing transport, replication, authority, prediction, lag compensation, demos, game mode or load harness without an evidenced defect.

| ID | Remaining work | Acceptance and dependencies |
| --- | --- | --- |
| R6-01 | Repeat impaired matches and cross-platform correctness | After M2/M5 integration, run 10 clients for full 64/128 Hz matches with 100 ms latency, 2% loss and documented jitter/reorder. Require zero prediction/desync errors and 10/10 world convergence. Confirm downstream <64 kbit/s/client on average over the full match and report per-client/worst-case values. Exercise Linux GCC/Clang combinations and Linux-server/Windows-MSVC-client interoperability, reconnect, map rotation, console/RCON, spectator and replay behavior. Do not newly claim cross-platform demo compatibility unless separately tested. |
| R6-02 | Qualify the 24-hour soak | Preserve the now-completed older local report. Add source/executable identities to new reports and run the updated candidate for ≥86,400 s with bots, rotation and documented client load. Success requires `running == false`, `ok == true`, completed duration, expected process exits, no crash and flat memory under the predeclared tolerance. Verify final status rather than inferring success from an interim RSS trend. Run as a durable job that survives an interactive agent session; archive its terminal result and logs. Depends on R0-01, R2 integration and R6-01. |
| R6-03 | Close strict server and client performance gates | On the named server host with client load separated/pinned, require **maximum server tick <2 ms at 64 Hz with 10 players**; log wall and CPU components, scheduling interruptions and all outliers. A low p99 or CPU-only isolated microbenchmark cannot replace the gate. Require **≥240 fps at 1080p** on the named reference client/map/preset. Profile and fix misses while preserving gameplay/visual workload, then repeat correctness tests. Depends on R0-02/04 and R6-01. |
| R6-04 | Refresh protocol fuzzing and hosted qualification | Run ≥1 measured CPU-hour of the authenticated/unauthenticated server and hostile-client/server protocol harness under sanitizers on the updated code; retain seeds and coverage. Execute existing network Windows and CI workflows, repair failures, and record URLs for matches, cross-compiler/platform runs, fuzzing and soak. Independent adversarial/cryptographic review is R8-06. Depends on the relevant M2/M5/network changes. |

A completed 24-hour soak does not establish <2 ms ticks, 240 fps, Windows correctness or final-candidate provenance. Each has its own artifact and status.

## 10. M7 — Build and qualify playable Capstone B

### Headless implementation versus product integration

| Package | Credited implementation | Remaining product work |
| --- | --- | --- |
| M7-01 Partition | Async cells, budgets, binder, tests | Authored cooked cells, visible residency and streaming policy: R7-01/02/04 |
| M7-02 Origin | Rebase and camera-relative paths, tests | Long on-foot/driving/render/physics/save sessions across rebases: R7-01/08/09 |
| M7-03 Terrain | Sampling, mesh/LOD, physics, sculpt/paint model | Editor panel, authored materials and runtime rendering: R7-03/04 |
| M7-04 HLOD/foliage | Proxy/LOD/impostor builders and instancing | `gecook` output, authored clusters, measured draw-call benefit: R7-03/04 |
| M7-05 GPU/streamers | Indirect/Hi-Z and budget models | Real AssetSystem requests, residency and full-frame rendering: R7-04 |
| M7-06 Environment | Time/weather/atmosphere model and render pass | Renderer integration, authored sky/clouds, wetness/rain VFX: R7-04 |
| M7-07 Vehicles | Physics, entry/exit, camera, damage, audio emitter | Authored/tuned cars and real engine/tyre clips: R7-06 |
| M7-08 Nav/AI | Tiled bake/streaming/query and behavior trees | Full-world nav bake and steering: R7-05 |
| M7-09 Population | Traffic/pedestrian state, lane model, simulation LOD | Lane authoring, meshes/animations, real near-player agents: R7-05/06 |
| M7-10 Game layer | Missions/map model/full-world save | HUD/map texture upload, authored missions and playable save/load: R7-07/08 |
| M7-11 Capture | Headless telemetry/harness | GPU/VRAM measurements, visible-geometry validation and hosted qualification: R7-09/10 |

These subsystem credits do not mark any row's complete end-to-end work package or the M7 milestone Verified.

### R7-01 — Establish the playable client and first authored cell

**Proposed product:** `games/capstone_world/`, `geworld` executable, a cooked world manifest and launcher/docs. **Depends on:** R2 core contracts and working M5 input/UI/audio/animation integrations.

Start with one authored cell using the existing character, camera, vehicle, partition and save systems. Provide spawn, on-foot movement, enter/drive/exit, pause/settings and debug telemetry. Integrate origin rebasing consistently across camera, physics, animation, effects, sound and streamed objects. Use runtime asset handles; no source parsing in the client.

**Accept:** a real window renders the authored cell and a human can walk/drive/save/reload it on Linux and Windows. This first slice is a prerequisite for scaling content, not proof of the 4 × 4 km gate.

### R7-02 — Author the complete 4 × 4 km world

**Depends on:** R7-01 and R7-03 tooling. Navigation/steering in R7-05 follows the authored collision/road content; it is not a prerequisite for producing that content. Design an original city/countryside layout, roads and a connected drive route that supports 200 km/h, spawn/mission locations, terrain, props, collision, cell boundaries, streaming look-ahead and content budgets. Record licenses/provenance for every asset. The cell grid may extend outside the playable bounds; document actual authored coverage rather than equating a procedural grid extent with finished content.

Cook world/cell manifests and stable references through `gecook`; define reproducible incremental cooking and validation for missing/cyclic references. Begin with representative dense/sparse cells, budget them, then expand the full area.

**Accept:** all playable 4 × 4 km coverage uses authored/cooked geometry and collision; route continuity, cell references and licensing checks pass. Empty procedural capture cells cannot substitute for this content.

### R7-03 — Finish terrain editor and offline HLOD tooling

**Touchpoints:** `world/terrain_tool.*`, editor panels, terrain serialization, `world/hlod.*`, `tools/gecook`. **Depends on:** R4 authoring contracts and R7-01.

Expose sculpt/paint controls in the editor with brush previews, stroke-coalesced undo/redo, save/reload and collision updates. Add deterministic cooker HLOD/impostor/foliage outputs, cache keys and dependencies for mesh/material/transform edits, with format versions and strict runtime validation. Use authored terrain/material/foliage assets.

**Accept:** an editor-created terrain edit survives save/cook/play, visual and collider surfaces agree, incremental changes rebuild the correct proxies, and HLOD reduces draws with recorded image-quality/collision expectations. Add loader fuzz coverage through R4-02/R8-07.

### R7-04 — Connect the renderer and real streaming requests

**Touchpoints:** terrain/environment/GPU-driven renderers, `TextureStreamer`, `MeshLodStreamer`, `AssetSystem`, partition binder and FrameGraph. **Depends on:** R7-01/03, M5 effects and R2 jobs/memory/VFS.

Turn streamer decisions into actual async asset requests, GPU uploads, residency accounting and eviction. Enforce main-thread upload budgets, cancellation, handle/reference lifetime and fences before eviction. Connect terrain, HLOD, foliage, Hi-Z/indirect drawing, sky/clouds, weather, wetness/rain effects and large-distance shadows in a complete camera-relative frame.

**Accept:** fast movement causes measurable load/LOD/eviction transitions without stale handles or missing visible geometry; corrupted/missing cells produce explicit diagnostics; authored scenes render through these paths. Capture real GPU residency and draw/dispatch results rather than summing planned budgets. Exercise rebases during active streaming and adverse I/O.

### R7-05 — Bake navigation and integrate population steering

**Depends on:** R7-02 collision/roads, R7-03 cooker and R7-04 cell lifetime. Bake nav tiles for the full world and author a connected lane graph. Bind nav load/unload to cells and connect pedestrian behavior/steering and traffic routing to actual obstacles, crossings, vehicles and streamed boundaries. Define simulation LOD transitions and save identity.

**Accept:** agents path across adjacent tiles, recover from unloaded/unreachable destinations safely, respect vehicle/obstacle rules and retain continuity across LOD/rebase/save. The gate's nearby active counts must represent actual participating agents; distant statistical-only counters cannot be counted as nearby pedestrians/vehicles. Full-world bake/cook validation and malformed-nav fuzzing pass.

### R7-06 — Finish vehicles and population content

**Depends on:** R5 animation/audio, R7-01/05. Author/license and tune car meshes, collision, suspension/handling, camera, damage states, engine/tyre clips and pedestrian/traffic meshes and animation sets. Define representative dense traffic and mixed on-foot/driving routes, including 200 km/h traversal where the design supports it.

**Accept:** human driving/entry/exit and collision sessions are usable, RPM/slip cues play through devices, animation and physics agree through rebases, and target population is visually present without violating streaming/frame budgets.

### R7-07 — Connect missions, world map and HUD

**Depends on:** R5-04 and R7-01/02/05. Upload generated map imagery through the render/UI interface, connect player/vehicle/mission markers and revealed terrain, and author playable mission/checkpoint sequences using existing mission components. Integrate pause/settings, rebinding, localization and accessibility rather than building a second incompatible settings system.

**Accept:** actual gameplay changes HUD/map/mission state; objective transitions and map reveal survive cell unload and save/load; scripted and human playthroughs complete the authored missions.

### R7-08 — Validate complete world save/load

**Depends on:** R7-04…07 and R8-07 save validation. Save during driving, mission transitions, weather changes, cell streaming and origin rebasing; restore scene, loaded-cell intent, origin, environment, population, missions and vehicle state transactionally. Restore runtime resources by stable references rather than serializing pointers or transient GPU handles.

**Accept:** canonical logical world hashes/state comparisons match across save/reload at arbitrary supported locations; visual gameplay resumes correctly; malformed/incompatible saves fail without partially mutating the live world. Include interrupted-write recovery and migration fixtures.

### R7-09 — Run the real rendered Capstone B gates

**Depends on:** R0-02/04 and R7-02…08. Attach the existing capture harness to the playable renderer and actual authored world. Record CPU/GPU/presentation time, process RAM, actual VRAM residency, nearby active populations and visible-geometry availability during a scripted **200 km/h** route at **1920×1080**.

Require **≥60 fps, no measured frame >25 ms, zero missing visible geometry, RAM <6 GB, VRAM <4 GB, at least 200 nearby pedestrians and 100 nearby vehicles**, plus a **two-hour soak with flat memory** and save-anywhere/reload equivalence. Preserve raw traces, screenshots/captures, route and build identities. Define the memory slope tolerance before running; unknown VRAM telemetry cannot be reported as zero or a pass.

**Accept:** all gates pass on the named reference machine with the actual content and client. The old 16.8 MiB headless capture is retained as a subsystem regression, not a replacement for this measurement.

### R7-10 — Add platform/CI qualification and close M7

**Depends on:** R7-09 and R1 Windows/current-core jobs. Keep fast headless tests in PR CI; add real-GL world smoke tests, editor/cooker content validation and scheduled reference-GPU long captures. Build/run the client, Recast/Detour and vehicle/content paths with MSVC. Record CI URLs, failures/fixes and final capture artifacts. M7 remains In progress until the authored playable product and all exit gates are proven.

## 11. M8 — Finish shipping across platforms and products

### Corrected package table

| Original package | Credited local work | Remaining scope |
| --- | --- | --- |
| M8-01 | Linux package/LTO, symbols/build IDs/debuginfod, SDK/API policy, GCC/Clang PGO pipeline | Windows package, oldest-supported Linux, MSVC PGO and both-capstone qualification: R8-01/02 |
| M8-02 | Linux crash/intake/symbolication and opt-in local telemetry | Windows minidumps and hosted authenticated TLS/retention/privacy deployment: R8-03 |
| M8-03 | Quality presets measured on two low-end GPUs | Reference/high-end/actual Steam Deck results for both products: R8-04 |
| M8-04 | Capstone A settings/rebinding/contrast/reduced flashes/Spanish | Capstone B, real gamepad navigation, screen-reader bridge, audio captions and language review: R8-05 |
| M8-05 | API reference, architecture guide and machine-played tutorial | Current SDK/docs plus an unaided newcomer exercise: R8-08 |
| M8-06 | Local security review, nine fixed findings, license audit and historical fuzzing | Independent/cryptographic review, semantic validation/fuzzing, save durability, package CVE scan: R8-06/07 |
| M8-07 | Lua sandbox and server mods | Current Windows/Linux validation: R8-09. Vulkan remains Deferred |

Every row has unfinished platform, product or review scope even where its Linux implementation is present. M8's exit gates are **Open**.

### R8-01 — Ship both capstones on clean supported Linux and Windows

**Touchpoints:** shipping presets, CPack/install rules, dependency bundling, `check_package.py`, SDK consumers and `.github/workflows/shipping.yml`. **Depends on:** R0-03, R1 packaging/MSVC work, R6 qualification and a playable R7 product for final closure. Start package infrastructure before Capstone B is finished.

Build Linux packages in the oldest supported distribution image; check the actual ELF/glibc requirements and bundled dependencies. Produce a Windows installer/store-ready ZIP layout using the supported MSVC/CRT policy. Include both capstones, cooked content/fonts/audio, tutorial, licenses and required runtimes; symbols remain matched and separately retained. Validate PDB/build-ID symbol availability before stripping/publishing packages.

**Accept:** on clean Linux and Windows systems without the build tree or development SDK, install/relocate, launch and play both capstones, complete a network match/replay, traverse/save/reload the world, load a mod where supported and run the tutorial consumer. Audit runtime library resolution and content paths. Preserve package hashes, supported-platform identifiers and execution artifacts. The historical clean-Arch Capstone A run cannot close the oldest-distro, Windows or both-capstone gate.

### R8-02 — Finish measured optimization, including MSVC PGO

**Depends on:** stable workloads from R6/R7 and the shipping toolchains. Investigate the historical open-world PGO regression using paired profiles and training-path coverage; keep PGO disabled by default until gains are demonstrated without unacceptable regressions. Add MSVC profile generation/training/use support with validation for missing, stale and incompatible profiles. Preserve existing GCC/Clang LTO/PGO correctness checks.

Use representative held-out Capstone A and B workloads, identical flags except the tested optimization, repeatable CPU/GPU measures and deterministic result/hash checks. Document profile identity and regeneration triggers.

**Accept:** all supported optimization pipelines build/test, stale/missing profiles are handled explicitly, and shipping defaults have measured justification. A working PGO pipeline is a separate claim from enabling PGO by default; no forced enablement to obtain a completion label.

### R8-03 — Validate Windows crashes and deploy the report service

**Depends on:** R1-02, R8-01 symbol/package layout and an identified hosting owner/environment. Compile/exercise Windows minidump generation for representative failures in stripped/package-equivalent clients/server, retain matching PDBs and verify source-level symbolication. Preserve the Linux signal-safe pipeline.

Prepare a concrete deployable intake/symbol-server configuration with authenticated TLS ingress, bounded uploads, access control, rate limits, storage limits, retention/deletion jobs, privacy notice and consent/revocation behavior. Keep report upload explicit/opt-in; protect secrets and restrict who can access reports. Perform staging acceptance before the intended production deployment; record the endpoint/environment and operator/runbook. Service access that is unavailable is a dependency to resolve, not a reason to call a local script deployed.

**Accept:** Linux and Windows packaged crash samples symbolicate against their exact binaries; unauthorized/oversized uploads are rejected; expired reports are actually deleted; consent and deletion behavior are tested. A hosted service health/deployment record exists, and local telemetry remains off until consent.

### R8-04 — Validate hardware presets on both capstones

**Depends on:** R0-02/04 and R6/R7 playable products. Run the preset benchmark/capture workflow on low-end, high-end and actual Steam Deck hardware with driver/power/display settings captured. Test controller input, settings persistence and suspend/resume on the handheld. A 1280×800 preset or a second low-end desktop does not substitute for the device.

**Accept:** publish a per-product/per-preset table of frame-time percentiles/maxima, CPU/GPU cost, RAM/VRAM, resolution and screenshots. Fix broken presets or clearly state supported quality/performance envelopes; do not claim every preset meets the same FPS target unless measured. Preserve the original reference-machine capstone thresholds independently.

### R8-05 — Complete accessibility/localization for both UIs

**Depends on:** R5-02/04 and R7-07. Carry Capstone A's existing behavior into the RmlUi migration and apply it to Capstone B: keyboard/gamepad-only navigation, visible focus, complete remapping, scale/contrast, reduced flashes and localized strings/layouts. Exercise real gamepad hardware rather than only synthetic key events. Have a native Spanish speaker review language and truncation/formatting.

Add a platform accessibility bridge exposing menu/control names, roles, states and focus to screen readers on supported Linux/Windows configurations. Add configurable captions for meaningful audio cues, including speaker/source/direction information where the gameplay design requires it. Define coverage against an inventory of actual controls/cues; color-only, audio-only or visual-only state must have an appropriate alternative within the declared feature scope.

**Accept:** complete representative tasks in each capstone using keyboard, gamepad and the selected real screen readers; retain results/screenshots and cue-to-caption tests. Localized high-scale layouts remain usable. List any unsupported feature explicitly; high contrast alone does not count as screen-reader support, and a volume slider does not count as captions.

### R8-06 — Obtain independent protocol and cryptographic review

**Depends on:** stable R6 protocol/authority code and the local review/regressions. Prepare protocol/state diagrams, key/nonce/replay handling, trust boundaries, resource budgets, abuse cases and reproducible attack harnesses for a reviewer who did not implement the system. Include pre-authentication ENet peer allocation and multi-address connection floods, RCON authorization and hostile-server behavior.

Resolve findings through bounded fixes and regression/fuzz cases. Prefer reviewed library/protocol mechanisms over custom cryptography. Record reviewer scope, report, severities, responses and verification. If a stateless pre-allocation challenge or transport change is required, version and test the wire protocol and client compatibility.

**Accept:** independent and cryptographic review artifacts exist; blocking findings are fixed and retested. An internal checklist or another local fuzz run cannot substitute for independence. All crash/data-loss findings enter the release defect register.

### R8-07 — Finish semantic loader/save validation and supply-chain checks

**Touchpoints:** importer/runtime loader inventory, save/world fields, pak/nav/animation/HLOD parsers, atomic-save paths, fuzz harnesses and dependency audit scripts. **Depends on:** the relevant formats from R4/R5/R7; begin existing-format hardening immediately.

Inventory all trust boundaries and add semantic checks for finite/ranged numbers, counts/allocation budgets, identifiers/references, enums, hierarchy cycles, versions and cross-field invariants. Reject invalid documents transactionally before mutating live state. Cover every source importer and cooked loader; generate valid structured corpora and then corrupt semantic fields rather than relying only on random bytes. Apply the same approach to M7 saves, navigation and new animation formats.

Complete save durability: write/fsync/atomic-replace/parent-directory synchronization on platforms where required, with the corresponding supported Windows persistence behavior. Test interrupted writes and restart recovery; failed or incompatible saves must not destroy the last valid save. Keep normal process-crash recovery and power-loss guarantees distinct and documented.

Generate source/package dependency inventories/SBOMs and run a timestamped CVE scan against the actual bundled libraries. Retain scanner/database versions and review applicable findings instead of declaring a package safe from an empty or stale scan. Reaudit licenses, attribution and asset/font/audio provenance for the final packages and new content. Native modules remain explicitly trusted code, outside the Lua sandbox guarantee.

**Accept:** semantic rejection/migration/durability regressions pass; current full fuzz budgets pass after fixes; independent findings are reconciled; package dependency/license/CVE reports are retained with remediation/disposition records. Unresolved crash/data-loss defects block release regardless of whether they were found by fuzzing or review.

### R8-08 — Validate docs and the unaided newcomer gate

**Depends on:** stable R8-01 SDK/packages and current public APIs. Rebuild Doxygen, update architecture/config/VFS/module integration and platform setup guides, and replay `FIRST_GAME.md` against relocated Linux/Windows packages. Preserve machine-played tutorial tests.

Recruit a person who did not write the tutorial and provide only the published prerequisites/package/docs. Record starting environment, completion, elapsed time and every point of confusion; implementation authors must not supply hidden setup commands or walk the participant through the exercise. Fix documentation/package defects and repeat the unaided attempt as needed.

**Accept:** a newcomer completes the tutorial and runs the resulting game without assistance; the session record and any required rerun are attached. Automated completion is supplemental evidence, not this gate.

### R8-09 — Requalify Lua; retain explicit Vulkan deferral

**Depends on:** R2/R6 integration and R8-01 packages. Run Lua/mod loading on supported Linux/Windows packages, including memory/instruction/time budgets, denied I/O/OS/debug/bytecode access, hostile callbacks, lifecycle teardown and server continuity. Rerun Lua fuzzing on the final interpreter/build.

**Accept:** real packaged server matches complete with the sample and hostile mods behaving as specified; sandbox tests/fuzzing pass. Record Vulkan as **Deferred by the 2026-11-14 decision**, with no implementation credited. Reopen only through a separate scoped backend decision covering RHI uniform/binding/command semantics, shader conversion and backend parity gates; it is not on the present critical path.

### R8-10 — Close the release defect and evidence gates

**Depends on:** every non-deferred milestone task and the final matrix below. Reconcile crashes/data loss from CI, soaks, fuzzing, crash intake, human play and independent review into R0-01's tracker. Triage all candidate failures, link fixes to regression tests and retest affected products/platforms.

**Accept:** no open crash/data-loss defect; no untriaged candidate failure masquerading as a clean tracker; both capstone packages pass on clean supported Linux/Windows; newcomer completion and all required CI/hardware artifacts refer to the qualified code/package. A release checklist cannot silently waive a failing original gate. Explicit scope changes require a new recorded decision and a revised product claim.

## 12. Required matrix and unchanged milestone exit gates

### Validation matrix for the final candidate

| Lane | Required configuration/workload | Evidence / owner role |
| --- | --- | --- |
| Linux build/regression | GCC and Clang × Debug/Release, warnings as errors; full CPU/network suites; headless and windowed targets | Hosted job URLs and raw logs / build owner |
| Windows foundation/network | MSVC Debug/Release `/WX`, headless/windowed, SDK consumers, server console, Linux↔Windows match validation | Hosted jobs plus GL-capable Windows runner results / platform owner |
| Memory/undefined behavior | Full relevant engine/game/tool tests under ASan+UBSan+LSan, including real GL where supported | Logs, scoped third-party suppressions and coverage / subsystem owners |
| Concurrency | Focused core plus full headless/async engine integration under TSan | Instrumented target/coverage list, zero unsuppressed engine races / core owner |
| Rendering | llvmpipe golden/real-GL tests plus reference Linux and supported Windows drivers | Images, GL debug counts, driver identity, M3/M5/M7 captures / render owner |
| Authoring | Windowed/headless editor, bit-identical round trips, real Blender export/cook/play, hot reload, cold pak load | Determinism hashes, timings, scripted output / tools owner |
| Fuzzing/security | Inventory-complete per-loader CPU budgets; ≥1 CPU-hour protocol; Lua; semantic saves/new formats | Corpus/coverage/timing/findings, independent reports / security and subsystem owners |
| Performance | Reference ECS, Sponza, Capstone 0, server/client FPS and rendered authored Capstone B | Raw CPU/GPU/frame/memory/latency traces / performance owner |
| Long-running | M3 600 s, Capstone 0 30 min, M6 24 h, rendered M7 2 h | Completed final-status reports, source/binary IDs, memory samples / validation owner |
| SDK/package | Install/relocation, `find_package`, `add_subdirectory`, public headers/API policy, clean oldest-Linux and Windows machines | Package/content/SBOM hashes and actual program execution / release owner |
| Human/device | Real sound cards, gamepad, screen readers, Spanish review, Steam Deck, unaided newcomer | Device/user test records with scope and failures / product validation owner |
| CI hygiene | Required jobs enumerate tests and fail for missing required tools/workloads; scheduled long/hardware jobs are attributable to the candidate | No missing URL, silent skip or unrelated-SHA pass / build owner |

Owner roles are responsibilities to assign, not claims that people or hardware have already been allocated. Record actual owners and dependencies in the task ledger before starting implementation.

### Original exit thresholds to preserve

| Milestone | Closure criteria |
| --- | --- |
| M1 | Clean Linux GCC/Clang and Windows MSVC Debug/Release builds with warnings as errors; all required labels including real GL; ASan/UBSan; rotating demo golden; installed/source consumers; enforced full format/tidy; failing-first coverage for original defects including corrected live gaps; docs/status agree; hosted URLs |
| M2 | 1M entities × 3 components iterate single-threaded in **<5 ms** on selected reference hardware; **100k create/destroy with zero allocations after warm-up**; headless without GL/GLFW/audio-device dependencies; integration TSan clean; **zero leaks at demo shutdown** with declared tracking coverage plus sanitizer validation; M1 remains green |
| M3 | Sponza and 10k instances with 256 lights/sun shadows render correctly; **≥144 fps at 1080p** on reference hardware; **600 s / zero GL debug errors**; no GL references outside the backend |
| M4 | Editor-authored level round-trips **bit-identically**; texture edit displayed in **<2 s**; cold Sponza pak load **<3 s**; each loader **≥600 CPU-seconds** fuzzed with no crash/sanitizer finding |
| M5 | Playable shooting range with three weapons, moving targets, props, animation/effects/audio/HUD/pause/settings; **30 min**, no leaks and **no frame >16 ms** on reference hardware; **≤1 engine-added frame** of mouse-to-photon latency |
| M6 | **10 clients**, full match at **100 ms / 2% loss**, no desync; **maximum tick <2 ms at 64 Hz** with 10 players; **<64 kbit/s average downstream/client**; **≥240 fps at 1080p** reference client; **24 h**, no crash/flat memory; protocol fuzzing **≥1 CPU-hour** clean |
| M7 | Authored playable **4 × 4 km**, **200 km/h**, **≥60 fps at 1080p**, **no frame >25 ms**, zero missing visible geometry; **RAM <6 GB, VRAM <4 GB** throughout; **≥200 nearby active pedestrians / ≥100 vehicles**; **2 h** flat-memory rendered soak; save anywhere/reload-equivalent world |
| M8 | **Both capstones** install/run from packages on clean supported Linux and Windows; newcomer completes tutorial unaided; earlier gates pass in attributable CI/hardware jobs; **no open crash/data-loss defect** in the maintained tracker |

Tests that exercise smaller/synthetic worlds remain useful regression tests. They do not lower these exit thresholds. Final candidate evidence must name both product and workload so a headless smoke pass cannot be mistaken for the rendered capstone gate.

## 13. Initial task queue and update procedure

Start with these bounded deliverables:

1. **R0-01:** create the evidence manifest schema and defect register; preserve the completed M6 run and explicitly mark its provenance limitation.
2. **R0-02/03/04:** document reference/server/hardware access, supported OS/toolchains and measurement semantics. Keep unprovided external resources visibly Open while independent coding proceeds.
3. **R1-01/02:** implement the three live integration regressions and foundation MSVC jobs. Run the existing Linux baseline immediately through R1-03 and attach failures/fixes rather than waiting for all later work.
4. **R2-01/02:** define the production dependency DAG, split targets incrementally with working consumers, and enforce graph checks.
5. **R2-06/07/08:** establish diagnostics/config/VFS contracts; integrate persistent settings once the VFS adapter exists. **R2-03/04/05** then finish allocator and job adoption and expand sanitizer workloads without abandoning per-change regressions.
6. **R2-09/10/11:** preserve test identity through Catch2 migration, add same-runner performance CI and close the core gate set.
7. Follow Stages C–F in section 3, promoting statuses only when each task's acceptance evidence exists.

For every completed task, update this document's status ledger in the same PR, attach evidence, and list dependent tasks now unblocked. If a task exposes additional work, add a child ID and acceptance criteria instead of changing Partial to Implemented prematurely. Keep the original package ID in every child task/PR description so the remaining work can always be traced back to M1–M8.

Recommended ledger columns:

| Task ID | Implementation | Validation | Owner | Dependencies | Source/package identity | Evidence / CI URL | Remaining work |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Example only | Not started / Partial / Implemented / Deferred | Not run / Failed / Local pass / Verified | Assign before execution | IDs or external resource | Exact identifiers | Links, never a guessed pass | Concrete gap |

**Planning completion is not milestone completion.** This document authorizes no new release claim: M2, M5 and M7 still require substantial implementation, M1/M3/M4/M6 require current external qualification, and M8 requires both products and all shipping evidence before its exit gates can close.
