# M6 evidence (Capstone A), 2026-11-14

Raw outputs behind section 8.7 of `docs/plan/engine-production-plan.md`. Machine:
a laptop with an Intel i7-8665U (4 cores / 8 threads), Intel UHD 620 and NVIDIA
Quadro P520 (PRIME offload), Linux 7.2 with Hyprland on Wayland. Compilers: GCC 16.2.1, Clang 23.1.3.
Every match ran through `scripts/run_network_match.py` at its defaults:
first to five, 105 s rounds, 100 ms round trip, ±10 ms jitter, 2% loss, 5%
reordering, applied below ENet.

| File | What it is |
| --- | --- |
| `m6-match-64.json` | Full 64 Hz match. Server pinned to CPU 0, load on CPUs 1–3 and 5–7, recorded and replayed. The gate run. |
| `m6-match-64-placed-run1.json` | The first pinned 64 Hz run. Same result; it has no CPU-time fields. |
| `m6-match-64-unplaced.json` | 64 Hz with no CPU placement: the server shares CPUs with the clients and the proxy. |
| `m6-match-128.json` | Full 128 Hz match, pinned. It keeps the 64 slowest ticks with CPU time. The gate run. |
| `m6-match-128-run1.json` | The first pinned 128 Hz run. Its slow-tick list kept only the first 64, so its 28 ms maximum tick is unexplained. |
| `m6-match-64-gcc-server-clang-clients.json` | GCC 16 `geserver` against Clang 23 `geclients`: cross-compiler prediction. |
| `m6-tick-isolation/` | The server's tick work in one process on CPU 0, kept busy and then paced at 64 Hz: source, CMake file and output. |
| `m6-fps-nvidia-p520.json`, `m6-fps-intel-uhd620.json` | `gefps --autoplay --render-size 1920x1080 --quality competitive --benchmark 30` in a live match against `geserver --bots`. |
| `m6-fuzz-1cpu-hour.json` | `run_protocol_fuzz.py --cpu-seconds 3600 --jobs 4` (ASan + UBSan + LSan). |
| `m6-soak-24h.json`, `m6-soak-24h.log` | `run_server_soak.py --seconds 86400`, started 2026-11-14 10:35 −05:00. The JSON is rewritten every 5 minutes until the run ends. |
| `superseded-m6-headless-slice/` | Evidence from the replaced first M6 pass. It does not describe this code. |

Code state: everything above ran on the final M6 sources, with two exceptions
in diagnostics only. `m6-match-64.json` and the two `run1` files were produced
before `ServerStats::slowTicks` changed from keeping the first 64 slow ticks to
the 64 slowest; the 64 Hz run had only 15 slow ticks, so its list is complete.
`m6-match-64-unplaced.json` and `m6-match-64-placed-run1.json` predate the
`cpu_ms` and `flush_ms` fields.

No account key, server seed or identity is stored here: the runners generate
them in temporary directories.
