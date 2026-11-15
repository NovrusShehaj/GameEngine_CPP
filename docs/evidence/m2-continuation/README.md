# M1–M8 continuation, 2026-11-15

This run continued the M2 implementation already in the working tree. It did
not complete all eight milestones. Machine/compiler details and the base commit
are in [machine.json](machine.json); these results include uncommitted changes.
This laptop has **not** been selected as the plan's reference machine.

## Changes and failing-first evidence

| Change | Evidence |
| --- | --- |
| Restore a pool slot's free-list link when a constructor overwrites it and throws; reject overflowing chunk sizes | [pool-before.log](pool-before.log); the pool regression and overflow test pass under both sanitizers |
| Isolate parallel dispatch state, propagate callback exceptions, execute nested work without waiting on occupied workers, and join only the graph/scheduler's own work | [nested-graph-before.log](nested-graph-before.log); nested loops/graphs/scheduling, concurrent dispatches and exception recovery are covered in the core suite |
| Make logger levels and counters atomic | [logger-tsan-before.log](logger-tsan-before.log) shows the actual pre-fix race; the same concurrent test passes after the fix |
| Reject benchmark false passes (failed gates, removed workloads, malformed/nonfinite measurements); create the recording directory | [benchmark-checker-before.log](benchmark-checker-before.log), [benchmark-checker-after.log](benchmark-checker-after.log): eight tests pass after seven failing assertions before the fix |
| Count aligned allocation and the maximum allocations across repetitions; always run churn at 100k entities; measure the same command-buffer operation every repetition | [benchmarks.json](benchmarks.json), [benchmarks.log](benchmarks.log); allocation counts are no longer just those of the fastest repetition |
| Repair the SDK symbol gate after the ECS rewrite | Two removed baseline entries named private ECS helpers, not public API; see [SDK policy](../../SDK_POLICY.md). The full SDK gate remains enabled |

The focused `tests/core` CMake project compiles the actual job, allocator,
logger, ECS and scheduler sources. It is not a production module split and
does not replace full-engine sanitizer testing. `.github/workflows/ci.yml`
now runs that core suite with ThreadSanitizer; no hosted run URL is claimed.

## Validation

| Check | Result | Output |
| --- | --- | --- |
| GCC Release, warnings as errors | 19/19 CTest tests pass; 514 CPU, 20 real-GL and 31 network cases | [release-ctest.log](release-ctest.log), [suite-counts.log](suite-counts.log) |
| GCC headless Release, warnings as errors | 12/12 CTest tests pass; 403 CPU and 31 network cases | [headless-ctest.log](headless-ctest.log), [suite-counts.log](suite-counts.log) |
| Core Clang TSan | 24/24 cases pass, no report | [core-tsan.log](core-tsan.log) |
| Core Clang ASan/UBSan/LeakSanitizer | 24/24 cases pass, no report | [core-asan-ubsan-lsan.log](core-asan-ubsan-lsan.log) |
| Benchmark-report regression tests | 8/8 pass | [benchmark-checker-after.log](benchmark-checker-after.log) |
| Headless symbol check | Zero unresolved GL/GLFW/audio-device references | [headless-symbols.log](headless-symbols.log) |
| Formatting and targeted tidy | 333 files formatted; targeted checks pass | [format.log](format.log), [targeted-tidy.log](targeted-tidy.log) |

Local best of seven: **3.813 ms** for 1M entities × 3 components; **6.739 ms and zero allocations** for 100k create/destroy after warm-up. The allocation count is the maximum across all measured repetitions. Both local benchmark checks pass. The real-GL suite, editor, graphical network client/replay and first-game tutorial all ran successfully.

Both Release builds use warnings as errors. The local CMake/Ninja tools are
under `/tmp/ge-tools/bin`, added to `PATH` for these commands:

```sh
cmake --build build/release -j 4
cmake --build build/headless -j 3
LIBGL_ALWAYS_SOFTWARE=1 MESA_GL_VERSION_OVERRIDE=4.6 MESA_GLSL_VERSION_OVERRIDE=460 \
  ctest --test-dir build/release --output-on-failure
ctest --test-dir build/headless --output-on-failure

cmake -S tests/core -B build/core-tsan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_COMPILER=clang++ -DGE_CORE_TSAN=ON
cmake --build build/core-tsan -j 2
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build/core-tsan --output-on-failure

cmake -S tests/core -B build/core-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_COMPILER=clang++ -DGE_CORE_ASAN=ON
cmake --build build/core-asan -j 2
ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build/core-asan --output-on-failure

build/release/benchmarks/ge_bench --repeat 7 --gates \
  --json docs/evidence/m2-continuation/benchmarks.json
python3 tests/m2_benchmark_test.py
clang-tidy --warnings-as-errors='*' engine/src/core/job_system.cpp \
  engine/src/core/memory.cpp engine/src/core/log.cpp engine/src/ecs/scheduler.cpp \
  benchmarks/main.cpp -- -std=c++20 -Iengine/include
```

Socket/display tests ran outside the restricted sandbox. LeakSanitizer also
needed that environment for thread inspection; its initial sandbox failure
was a runtime restriction, not a clean leak-check result. TSan ran successfully
inside the sandbox. The real-GL run uses Mesa software rendering on the
existing desktop display, not Xvfb or a performance GPU.

The format check covered all 333 project `.h`, `.cpp` and `.inl` files under
`engine`, `tools`, `games`, `tests` and `benchmarks`, excluding vendored GLAD
and `engine/src/third_party`. See [format.log](format.log) and
[targeted-tidy.log](targeted-tidy.log). Tidy used the repository's enabled
checks; this was a targeted run, not the full hosted job.

## Limits and remaining work

The plan's current status and next actions are in sections 8.3, 8.10, 8.11 and
10 of [the production plan](../../../.agents/engine-production-plan.md).
The core suite passes 24 cases under TSan and ASan/UBSan/LeakSanitizer:
[TSan](core-tsan.log), [case list](core-tsan-cases.log),
[ASan/UBSan/LSan](core-asan-ubsan-lsan.log), [case list](core-asan-cases.log).

Allocator adoption and demo-shutdown reporting, the production module split,
typed config, VFS integration, work stealing, full diagnostics, Catch2 and a
same-runner base/head performance CI comparison remain incomplete. The new
benchmark checker tests are not that performance CI job. Timing results here
are local observations, not reference-machine gates or before/after speedup
claims.

M5 still needs runtime integration and a shooting-range capstone; M7 still
needs authored content and a playable client. Windows, hosted CI, high-end and
Steam Deck measurements, newcomer review and other shipping gates remain open.
Historical M3–M8 soaks, fuzz campaigns and package evidence have not been rerun
by this continuation. The existing M6 24-hour soak is a separate running
process on an earlier executable; an in-progress report cannot close its gate.

M6 snapshot when this evidence was written: At the evidence snapshot, the separate existing soak reported 76,205.9 s (21.17 h) of 86,400 s, `running: true`, `ok: false`, and RSS drift -2,988 KiB against a 4,096 KiB limit.
