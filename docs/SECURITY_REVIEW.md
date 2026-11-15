# M8 security review: 2026-11-14

Scope: network ingress, runtime and cooker loaders, native and scripted mods,
save writes, crash reporting and the release scripts. This is a review by the
engine's own developers (source inspection, targeted tests, fuzzing), not an
independent audit or penetration test, and it does not claim every
vulnerability is fixed. The M8-06 gate also asks for an independent review;
that has not happened.

## Findings fixed in M8

Each fix has a regression test. For M8-S04 to M8-S07 the test or fuzzer is known to have failed before the fix; M8-S01 to M8-S03 came from an earlier pass whose before/after runs were not recorded.

| ID | Severity | Finding | Fix | Regression |
| --- | --- | --- | --- | --- |
| M8-S01 | data loss | `writeSaveFile` fell back to copy-overwrite when rename failed and reused one error code for two operations: a failed copy followed by a successful cleanup reported success, and could lose the old save. | Exclusive temporary in the same directory, checked writes and flush, OS atomic replace; a failed replace leaves the original intact. | `m8_shipping_tests`: failed save replacement preserves existing data |
| M8-S02 | crash | `NavMesh::addTile` passed any non-empty bytes to Detour 1.6, which reads the tile without checking lengths. | Header, section lengths, counts, coordinates, indices and BV tree validated first; a bad tile cannot evict the previous one. | `m7_navigation_tests`: malformed Detour tiles; `fuzz_shipping_loaders` |
| M8-S03 | resource use | `readSaveFile` and localization parsing read whole inputs before applying limits. | Saves stop at 16 MiB; localization at 1 MiB, 16 KiB per line and bounded tables, applied transactionally. | `m8_shipping_tests`, `m5_ui_tests` |
| M8-S04 | denial of service | ENet allocates a peer for every CONNECT datagram before any authentication, and the engine set no per-address cap. One source could take all 32 slots and lock players out. | Connection requests are rate-limited per source address and globally in ENet's `intercept` hook, before a peer exists, and ENet's `duplicatePeers` caps peers per address (`ConnectLimits`). | `m6_network_tests`: a connection flood from one address cannot take every slot. It shows the lockout with limits off and its absence with them on. |
| M8-S05 | denial of service | Lua sandbox: Lua 5.4 runs `__gc` finalizers with debug hooks disabled, so a finalizer loop escaped the instruction budget and hung the host. | `setmetatable` refuses metatables with `__gc`. Objects are only marked for finalization at that call, mods cannot create userdata, and `debug` is absent. | `m8_lua_tests`: `__gc` refused (the test hung before the fix) |
| M8-S06 | denial of service | Lua sandbox: C-library loops outside the budget. `string.rep("", 1e15)` looped 10^15 times, `table.move` iterated any range, and `table.insert`/`remove` shifted over a `__len`-inflated length. | `string.rep` short-circuits empty strings and refuses results over the memory ceiling; `table.move` is capped at 2^20 elements; `__len` is refused. | `m8_lua_tests`; found by `fuzz_lua_sandbox` |
| M8-S07 | denial of service | Lua sandbox: one VM instruction can make C do O(length) work on a big string (copy, compare, search), unseen by an instruction count. | A wall-clock deadline is checked every 100 instructions, single allocations are capped at 256 KiB, and allocated bytes are charged to the budget. | `m8_lua_tests`: C-side work is bounded (found by the fuzzer) |
| M8-S08 | licence | Four libraries bundled into Linux packages (Brotli, bzip2, libpng, zlib) had no notice in the package. | Notices added; `audit_dependencies.py --package` fails on any bundled library without one. | the package audit, run by `check_package.py` |
| M8-S09 | release blocker | The `shipping` preset could not configure at all (`install(RUNTIME_DEPENDENCY_SET)` argument order), so no package with bundled libraries had ever been built. | Fixed; the packages in 8.9 are built from it. | configuring the preset |

## Reviewed boundaries

| Surface | Controls | Still open |
| --- | --- | --- |
| ENet and handshake | ≤ 32 peers, ≤ 16 per address, connect rate limits; per-account keys; Ed25519 server identity; X25519 + ChaCha20-Poly1305; replay windows; handshake expiry | A flood from many spoofed addresses still reaches peer allocation: ENet has no stateless cookie. Independent cryptographic review. |
| Input, ACK, RPC, RCON | strict codecs; authenticated sessions; command and RPC token buckets; bounded queues; separate RCON key | Key rotation and firewall policy are deployment work. |
| Replication and demos | relevance filters; bounded deltas and baselines; per-frame checksums; replay verification | — |
| Cooked formats, pak, scene, prefab, level, manifest, shader preprocessor | size, schema, version and path bounds; 13 libFuzzer targets | — |
| Source importers (glTF, PNG, JPEG, HDR, WAV, Basis) | cooker and editor only (D-12); pinned middleware | Not all fuzzed: run untrusted authoring inputs in a constrained process. |
| Saves and world cells | bounded reads, versions, atomic writes | Semantic validation of every M7 field; directory fsync for power loss. |
| Native game modules | ABI-version rejection | Native modules run arbitrary code by design: never load untrusted ones. |
| Lua mods | the sandbox above; observe-only server API; fuzzed | — |
| Crash handler | async-signal-safe writer; private (0600) files; no memory contents; disabled under sanitizers | Windows path written but never compiled. |
| Symbol server, crash intake | read-only, strict parsing, size caps, bound to localhost | Authentication, TLS and retention belong to the deployment. |

## Fuzzing on the final code

All 16 libFuzzer targets (network protocol, the cooked-format and pak loaders,
shader sources, TGA, Detour tiles and saves, and the Lua sandbox) ran for
600 s each under ASan + UBSan + LSan: 270.1 million executions and no
findings. The network protocol also ran for one measured CPU-hour (487,225
executions), with no findings. Reports: `docs/evidence/m8/fuzz/`.

## Dependencies

`python3 scripts/audit_dependencies.py` verifies every retained notice by hash
and that every CPM package is inventoried. `--package PREFIX` maps every shared
library a package ships to its notice and records the host package each came
from. `THIRD_PARTY_NOTICES.md` lists both. No CVE scan has been run on the
bundled system libraries; record their versions per release (the audit does)
and scan them in CI.

## Open release blockers

| ID | State | Description |
| --- | --- | --- |
| M8-B1 | open | No package has been installed and run on a clean Windows machine; the Windows build itself has never run. |
| M8-B2 | open | Capstone B has no playable, packaged client, so its UI has had no accessibility or localization pass. |
| M8-B3 | open | Independent protocol and loader review; a newcomer run of the tutorial. |
| M8-B4 | open | Hosted CI has never run, so "all earlier gates pass in CI" is unproven. |

No crash or data-loss defect found in this pass is open. That covers this
review's findings, not the whole engine: there is no tracker that could prove
the general "no open crash or data-loss defect" gate.
