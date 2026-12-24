# M8 evidence (2026-11-14)

Raw outputs behind section 8.9 of `docs/plan/engine-production-plan.md`. Machine:
a laptop with an Intel i7-8665U, Intel UHD 620 and NVIDIA Quadro P520 (PRIME
offload), Arch Linux with glibc 2.44, GCC 16.2.1 and Clang 23.1.3.

| Path | What it is |
| --- | --- |
| `clean-linux/` | The packaged build (stripped TGZ, extracted elsewhere) run inside a minimal Arch Linux root filesystem (`archlinux-bootstrap` of 2026-11-01, checksum verified) under `bwrap`, with no host libraries. `headless-run.log`: library resolution, a full match with 4 real clients plus bots and the sample mod, demo replay, a strict open-world capture and a crash test, all in the pristine root. `graphics-run.log` and `clean-root-gefps.png`: the same root with only the packages in `graphics-packages-added.txt` (Mesa, GLVND, Wayland/X11 client libraries) added, running `gefps` against a server in the sandbox. The scripts are beside the logs. |
| `accessibility/` | The Spanish settings menu; the Spanish high-contrast HUD at 1.5× scale before and after the layout fix; and the kill feed over the score panel before its fix (`before-fix-kill-feed-over-score.png`) and clear of it after (`kill-feed-clear-of-score.png`). |
| `pgo.json` | `scripts/pgo_build.py`: CPU time of the LTO-only build against LTO + PGO on recordings and a capture the profile was not trained on, best of 7, with replay hashes compared. Match replays 1.2–1.9% faster with identical hashes; the open-world capture 1.55× slower. |
| `pgo-without-partial-training.json` | The same before `-fprofile-partial-training` (capture 1.9× slower). Its two recordings shared a file name, so it reports one; `pgo_build.py` now keys them apart. |
| `presets/` | `scripts/benchmark_presets.py`: `gefps --benchmark` per quality preset on both GPUs in a live bot match, with a screenshot each; `summary.json` collects them. |
| `fuzz/` | The final fuzz campaigns on the final code. `campaign.md`/`.json`: all 16 libFuzzer targets for 600 s each under ASan + UBSan + LSan, 270.1 million executions, 0 findings. `protocol-1cpu-hour.json`: the network protocol for one measured CPU-hour (3,615 s, 487,225 executions), 0 findings. |

The package itself and its symbol store are not committed (108 MB and 227 MB);
`build/m8-package/` holds them after `docs/SHIPPING.md`'s commands.
