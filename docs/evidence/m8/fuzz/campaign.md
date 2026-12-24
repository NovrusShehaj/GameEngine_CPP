# Fuzz campaign results

- Date: 2026-11-14 21:11 EST
- Budget: 600 s per fuzzer, single process (= 10 CPU-minutes each)
- Toolchain: clang version 23.1.3; `-fsanitize=fuzzer,address,undefined`, `detect_leaks=1`
- Command: `scripts/run_fuzz_campaign.py --build build/fuzz --seconds 600 --jobs 6`

| Fuzzer | Result | Executions | Exec/s | Coverage | Features | Corpus (seeds) | Peak RSS |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `fuzz_network_protocol` | clean | 65,529 | 109 | 3768 | 4965 | 417 (150) | 173 MB |
| `fuzz_cooked_mesh` | clean | 9,770,896 | 16,257 | 550 | 1079 | 243 (2) | 553 MB |
| `fuzz_cooked_texture` | clean | 14,194,827 | 23,618 | 251 | 446 | 112 (6) | 507 MB |
| `fuzz_cooked_material` | clean | 17,288,912 | 28,766 | 222 | 335 | 89 (2) | 521 MB |
| `fuzz_cooked_shader` | clean | 2,357,661 | 3,922 | 681 | 1032 | 96 (2) | 508 MB |
| `fuzz_cooked_audio` | clean | 17,829,610 | 29,666 | 162 | 260 | 71 (2) | 549 MB |
| `fuzz_cooked_scene` | clean | 1,608,708 | 2,676 | 3147 | 5517 | 616 (7) | 455 MB |
| `fuzz_cooked_prefab` | clean | 5,487,904 | 9,131 | 2118 | 3557 | 353 (2) | 427 MB |
| `fuzz_cooked_level` | clean | 6,284,095 | 10,456 | 2289 | 3788 | 417 (2) | 429 MB |
| `fuzz_cook_manifest` | clean | 2,659,024 | 4,424 | 440 | 1779 | 461 (1) | 428 MB |
| `fuzz_component_stream` | clean | 2,947,863 | 4,904 | 1957 | 2992 | 287 (12) | 372 MB |
| `fuzz_pak_archive` | clean | 12,275,667 | 20,425 | 298 | 766 | 112 (1) | 460 MB |
| `fuzz_tga` | clean | 163,627,471 | 272,258 | 34 | 87 | 21 (7) | 541 MB |
| `fuzz_shader_source` | clean | 1,225,743 | 2,039 | 272 | 397 | 78 (10) | 431 MB |
| `fuzz_shipping_loaders` | clean | 11,822,088 | 19,670 | 586 | 2283 | 849 (3) | 331 MB |
| `fuzz_lua_sandbox` | clean | 633,042 | 1,053 | 3204 | 13050 | 1929 (13) | 963 MB |

