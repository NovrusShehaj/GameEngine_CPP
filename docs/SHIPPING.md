# Release engineering

How to build, package, symbolicate and support a release. Measured results and
the open gates are in sections 8.9 and 8.12 of the implementation plan.
The latest qualification ledger distinguishes successful historical CI/package
checks from the remaining clean-machine, hardware and newcomer gates.

## Build a release

```sh
cmake --preset shipping              # windowed: LTO, bundled runtime libraries, static C++ runtime
cmake --build --preset shipping --parallel
ctest --preset shipping --output-on-failure
cmake --install build/shipping --prefix "$PWD/dist/GameEngine-0.4.0"
cpack --config build/shipping/CPackConfig.cmake -B dist
```

`shipping-server` is the same without a window or GPU. The archive (TGZ on
Linux, ZIP on Windows) holds `bin/` (programs and `capstone.gepak`), `lib/`
(libengine.a and bundled shared libraries), `include/`, and `share/GameEngine/`
(licences, docs, examples, mods). Every program finds its libraries relative
to itself (`$ORIGIN/../lib`), so the directory can live anywhere.

What a Linux package depends on, and nothing more: glibc, `libgcc_s` and,
for the graphical programs, the system's OpenGL driver (Mesa or NVIDIA through
GLVND) and Wayland or X11 client libraries, which GLFW opens at run time.

- **glibc:** the build host's version is the floor. Newer glibc releases
  re-version some functions, so build releases on the oldest distribution you
  support. A package built against glibc 2.44 needs 2.43 at run time because
  of `atan2f` and `sqrtf`.
- **C++ runtime:** linked statically (`GAMEENGINE_STATIC_CXX_RUNTIME`).
- **Bundled libraries:** OpenSSL, FreeType and their whole dependency chain
  (libpng, zlib, bzip2, Brotli, zstd) ship in `lib/`.
- **No GL link:** no program links OpenGL, so the server and the tools start
  on machines with no GPU stack at all.
- **Search path:** packaged executables carry a transitive `RPATH`
  (`--disable-new-dtags`), so the bundled libraries' own dependencies also
  resolve from `lib/`, ahead of any system copy. `scripts/check_package.py` relocates and exercises a staged
install; `scripts/audit_dependencies.py --package` fails if any bundled library
lacks its licence notice.

## Verify the Windows release archive

The shipping workflow now transfers the final CPack ZIP to a **separate**
standard Windows hosted runner after packaging. It does not set up a Visual
Studio or vcpkg development environment in that job. On a clean Windows
machine (or another disposable Windows host), run the same check with Python:

```powershell
python scripts/check_windows_archive.py --archive "dist/GameEngine-0.4.0-Windows-AMD64.zip" --work "$env:TEMP/GameEngine-package-check"
```

The work directory must not already exist. The verifier checks the ZIP paths,
CRC, required files, app-local x64 runtime DLLs and SHA-256; extracts to a path
with spaces; starts the programs from a separate working directory with
system-only PATH and isolated temporary user state; plays a short bots-only
server match over loopback and replays its recording; then runs the strict
headless fly/drive capture and requires both passing records. Synthetic match
credentials and recordings are discarded. The JSON receipt and capture report
are kept as artifacts. A non-Windows system can use `--inspect-only` to check
the **actual** downloaded ZIP structure/hash/CRC; this does not run any .exe.

The new hosted gate does not prove execution on a virgin Windows OS (system
runtimes may already exist on hosted images), hardware graphics, physical
controller or an encrypted client/server match. Continue real clean-machine
and reference-device testing before making release claims. Linux's relocated
installed SDK test plays its tutorial under Xvfb rather than silently skipping
it when no display is present.

Never ship account keys, server identities, saves, core dumps or local
telemetry. Generate credentials on the destination machine (NETWORKING.md).

## Optimization: LTO and PGO

The shipping presets turn on link-time optimization (checked at configure
time; Release or RelWithDebInfo only). Profile-guided optimization is a
separate, explicit pipeline:

```sh
python3 scripts/pgo_build.py --work build/pgo --baseline build/shipping \
    --train-demo a.gedemo --train-demo b.gedemo \
    --measure-demo c.gedemo --measure-demo d.gedemo \
    --cmake-arg=-DCMAKE_PREFIX_PATH=... --json pgo.json
```

It builds an instrumented tree, trains it by replaying the `--train-demo`
recordings and running an open-world capture, rebuilds with the profile, then
measures CPU time against the LTO-only `--baseline` on different inputs
(`--measure-demo`) and checks every replay still reaches its recorded final
hash. GCC and Clang only. A missing profile, or a GCC profile directory with
no profiles, fails at configure time. Code the training never reached is
still built, just without profile data. With GCC a stale profile fails the
build. Clang only warns ("profile data may be out of date"): it keys profiles
by function name, so an untrained program's `main()` looks exactly like a
stale profile of the trained one's. `pgo_build.py` trains and builds in one
run, so it never uses a stale profile. `m8_optimization_pipeline` checks all
of this on both compilers. PGO is off in the shipping presets: it slowed the
open-world capture 1.55× in the last measurement (plan section 8.9). Keep SDK
builds without PGO so consumers need no profile runtime. MSVC PGO is not
implemented.

## Symbols and the symbol server

Release builds keep full debug information. Before stripping a *staged copy*
(never the build tree), publish its symbols by GNU build ID:

```sh
python3 scripts/symbol_store.py --store dist/symbols --strip dist/GameEngine-0.4.0/bin/* > dist/symbols.json
python3 scripts/symbol_server.py --store dist/symbols --port 8002
```

`symbol_server.py` serves the store over the debuginfod protocol
(`/buildid/<id>/debuginfo`), so GDB, elfutils and llvm-symbolizer fetch from it
directly (`DEBUGINFOD_URLS=http://host:8002`). It is read-only and binds
127.0.0.1; put it behind an authenticating TLS proxy before exposing it. On
Windows, keep the PDBs (`/Zi`, `/DEBUG:FULL`) and publish them with `symstore`.

## Crash reports

Every Capstone program installs the engine crash handler at start
(`diagnostics/crash_handler.h`). On a fatal signal (Linux) or an unhandled
exception (Windows), and on `std::terminate`, it writes a small text report,
`<program>-<time>-<pid>.gecrash`. The report holds the fault, the stack as raw
addresses, and every loaded module with its build ID, and Windows adds a
minidump. The program then dies with the original signal, so the OS core dump
still happens.

- Reports go to `--crash-dir DIR`, or by default `$XDG_STATE_HOME/GameEngine/crashes`
  (`~/.local/state/...`), or `%LOCALAPPDATA%\GameEngine\crashes`.
- `--no-crash-handler` leaves crashes to the OS. Sanitizer builds never install
  the handler.
- `--crash-test segv|abort|uncaught|worker-stack` crashes on purpose, to check
  a deployment end to end. `worker-stack` overflows a job-system worker's
  stack: a signal stack is per thread, so each thread the engine starts calls
  `prepareThreadForCrashReports()`, and a game's own threads should too.

The report contains module paths and times but no memory, arguments or user
data. A Windows minidump does contain stack memory. Nothing is uploaded
automatically. Sending a report is a separate, deliberate step:

```sh
python3 scripts/crash_report.py submit --report geserver-....gecrash --url https://crashes.example/v1/crash
python3 scripts/crash_intake.py --directory reports --symbol-server http://127.0.0.1:8002   # the receiving side
python3 scripts/crash_report.py symbolicate --report R.gecrash --symbol-server http://127.0.0.1:8002 --output R.json
```

The intake parses reports strictly, keeps them with a random id, and
symbolicates each by build ID (function, file, line, and inlined frames).
Before you accept reports from players, put it behind an authenticating TLS
proxy, set a retention period and publish a privacy notice. Core dumps and
minidumps still work through `crash_report.py core`, which uses GDB or cdb.
`tests/m8_crash_pipeline_test.py` runs the whole chain on a stripped `geserver`.

## Telemetry

Performance telemetry is off unless the player opts in. They can tick "Share
performance statistics" in the settings menu, or pass `gefps --telemetry FILE`
for one run. It records aggregate frame timings only: a sample count,
mean, maximum and a 1 ms histogram. It records no identifiers, addresses, input
or positions. It is written locally, to
`<config>/telemetry/gefps-performance.json` or the given file. Turning consent
off clears the samples and deletes that file. The engine never uploads it.

## Settings, quality presets and accessibility

`gefps` keeps its settings in `$XDG_CONFIG_HOME/GameEngine/gefps.cfg`
(`%APPDATA%\GameEngine` on Windows) and the key bindings beside them. Choose
another directory with `--settings DIR`, or use neither with `--no-settings`.
Automated runs (`--benchmark`, `--screenshot`, `--frames`, `--timeout`,
`--autoplay`) read no settings unless `--settings` is given. Command-line flags
override the file for one run. The pause menu (Escape) edits everything and
saves on every change:

- **Language:** English or Spanish.
- **Interface scale:** 1–1.5×. The HUD keeps every element on screen at the
  largest scale, even on narrow windows.
- **Flashes and contrast:** a reduced-flashes option hides muzzle and damage
  flashes, and a high-contrast HUD option adds solid backdrops.
- **Mouse:** sensitivity and invert-Y.
- **Hold or toggle:** crouch and walk can each be set to toggle instead of hold.
- **Graphics quality:** applies on the next start.
- **Telemetry consent.**
- **Rebinding:** every movement direction and action can take another key or
  mouse button. Gamepad bindings are kept, and a key is never bound twice.

The menus turn on Dear ImGui's keyboard navigation (arrows, Tab, Enter) and
gamepad navigation. No test drives either yet, and no gamepad has tried it.
Team colours are one palette, tested to stay distinct under protan, deutan and
tritan colour vision, and team names always accompany them.

Quality presets (`--quality` or the menu):

| Preset | MSAA | SSAO | Bloom | Fog | SMAA | 3D resolution |
| --- | --- | --- | --- | --- | --- | --- |
| competitive | 1 | – | – | – | – | window |
| low | 1 | – | – | – | yes | window |
| medium | 2 | yes | – | yes | yes | window |
| high | 4 | yes | yes | yes | yes | window |
| deck | 1 | – | – | – | yes | 1280×800 |

`deck` targets a Steam Deck-class handheld. It has been measured on the
machines in plan section 8.9, not on a Steam Deck.
