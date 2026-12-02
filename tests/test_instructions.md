# Testing & Verification Instructions

## 1. Build with Strict Warnings
On Linux (Ubuntu / Kali):
```bash
make clean && make
```
On Windows (MSYS2 MinGW64):
```powershell
mingw32-make clean
mingw32-make
```
Confirm zero compiler warnings under `-Wall -Wextra -Wpedantic -std=c11 -pthread`.

## 2. Sanitizer Builds (Linux Recommended)
```bash
# Memory & UB safety
make clean && make asan
./backend/dp_sim --algo hierarchy --philosophers 20 --mode duration --duration-ms 500 --think-us 200 --eat-us 200
./backend/dp_sim --algo chandy_misra --philosophers 20 --mode duration --duration-ms 500 --think-us 200 --eat-us 200

# Data-race detection with ThreadSanitizer
make clean && make tsan
./backend/dp_sim --algo hierarchy --philosophers 20 --mode meals --target-meals 20 --think-us 500 --eat-us 500
./backend/dp_sim --algo chandy_misra --philosophers 20 --mode meals --target-meals 20 --think-us 500 --eat-us 500
```

## 3. Automated Verification Suites
```bash
# C engine sweeps (N = 5, 10, 20, 40, 80) + interactive Pause/Step/Resume/Stop + CSV check
.venv/bin/python tests/verify_engine.py

# Flask API + E2E test suite
.venv/bin/python tests/test_api_and_e2e.py
```

## 4. Invariants Verified at Runtime by the C Engine
1. No simultaneous ownership of the same fork (`fork_owner` and `owner_eating` checks).
2. No philosopher eats without holding both required adjacent forks.
3. All acquired semaphores/locks are released on meal completion and clean shutdown.
4. No double acquisition (`first < second` checked in Resource Hierarchy).
5. Thread-safe per-philosopher and global diagnostics mutexes.
6. Fork ownership stays restricted to valid adjacent philosophers `(f - 1 + N) % N` and `f`.
7. Zero thread leaks (`pthread_join` called for every created thread before cleanup).
8. Deadlock watchdog checks progress continuously (`deadlock_detected == false`).
