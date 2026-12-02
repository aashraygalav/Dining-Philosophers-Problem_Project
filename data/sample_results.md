# Sample Experimental Output (`verify_engine.py` Sweep)

Recorded on Windows 11 (16 logical processors, MSYS2 MinGW64 `gcc 15.2.0` + `winpthreads`) using 450 ms duration runs (`think_us <= 200` random, `eat_us = 200`, `starvation_threshold_ms = 60`):

| Strategy | N | Total Meals | Min Meals | Max Meals | Max/Min Ratio | Jain Index | Mean Wait (ms) | Max Wait (ms) | Empirical Status |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| Resource Hierarchy | 5 | 87198 | 7670 | 45401 | 5.919x | 0.59784 | 0.020 | 1.895 | WARNING |
| Resource Hierarchy | 10 | 111098 | 5778 | 39769 | 6.883x | 0.55724 | 0.032 | 4.439 | WARNING |
| Resource Hierarchy | 20 | 144261 | 4110 | 32642 | 7.942x | 0.57549 | 0.052 | 3.527 | WARNING |
| Resource Hierarchy | 40 | 180210 | 2654 | 24720 | 9.314x | 0.60435 | 0.087 | 10.393 | WARNING |
| Resource Hierarchy | 80 | 202622 | 1516 | 16610 | 10.957x | 0.63450 | 0.160 | 36.240 | WARNING |
| Chandy-Misra | 5 | 87556 | 16298 | 18285 | 1.122x | 0.99839 | 0.021 | 1.045 | PASS |
| Chandy-Misra | 10 | 140262 | 13468 | 15086 | 1.120x | 0.99900 | 0.025 | 6.063 | PASS |
| Chandy-Misra | 20 | 206138 | 8997 | 11221 | 1.247x | 0.99706 | 0.034 | 4.870 | PASS |
| Chandy-Misra | 40 | 242526 | 5360 | 7056 | 1.316x | 0.99607 | 0.056 | 9.794 | PASS |
| Chandy-Misra | 80 | 276221 | 2553 | 5542 | 2.171x | 0.97282 | 0.100 | 29.468 | WARNING |

- Zero deadlocks and zero C synchronization invariant violations occurred across all runs.
- Raw CSV logs (`sample_*.csv`) and structured JSON summaries (`sample_*.json`) are saved in `data/logs/`.
- Note: These multi-core MSYS2/Windows numbers complement the historical single-core Linux Evaluation-1 baseline shown in `/api/baseline`.
