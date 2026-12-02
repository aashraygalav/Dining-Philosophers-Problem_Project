# Dining Philosophers OS Simulation Lab (`OS-B8-PRJ-04`)

**Project Title:** Custom Solution and Starvation Verification of the Dining Philosophers using Resource Hierarchies vs. Chandy-Misra  
**Student:** Aashray Galav (SAP ID: `590028245`)  
**Course:** Operating Systems · B.Tech CSE (CSF) · Semester III · Class `BT-CSE-SPZ-CSF-III-B8`  
**Faculty Guide:** Ms. Gaytri (Assistant Professor, Department of Systems, UPES)

---

## Central Research Question

> *"Both algorithms prevent deadlock, but how differently do they distribute resources and provide fairness under heavy thread contention?"*

---

## Architecture

1. **C11 POSIX Simulation Engine (`backend/`)**
   - `main.c` — CLI argument parser, Pthreads lifecycle manager, deadlock watchdog, cooperative stdin controller, NDJSON live stream emitter.
   - `philosopher.c/.h` — Monotonic timing (`CLOCK_MONOTONIC`), thread-safe state/stat updates, cooperative pause/step/stop checkpoints.
   - `resource_hierarchy.c/.h` — Strategy A: Dijkstra's asymmetric resource hierarchy using POSIX semaphores (`sem_init`, `sem_wait`, `sem_post`), always acquiring `min(left, right)` before `max(left, right)`.
   - `chandy_misra.c/.h` — Strategy B: Shared-memory adaptation of Chandy-Misra's dirty/clean fork protocol using per-fork `pthread_mutex_t` (locked in ascending `lo < hi` order) and `pthread_cond_t` waiting/notification.
   - `logger.c/.h` — Thread-safe CSV event logger and bounded recent-event ring buffer.
   - `statistics.c/.h` — Wait-time aggregation, Jain's fairness index `J = (Σx_i)² / (N · Σx_i²)`, most/least served ratio, throughput, and evidence-based starvation verification.

2. **Python 3 Flask Communication Bridge (`api/app.py`)**
   - Strictly acts as a lightweight local bridge (`127.0.0.1:5000`) spawning the compiled C binary via `subprocess`.
   - Streams real-time NDJSON snapshots over Server-Sent Events (`/api/sim/stream`), routes interactive control commands (`PAUSE`, `RESUME`, `STEP`, `STOP`), serves CSV/JSON downloads, and exposes `/api/baseline` (Evaluation-1 reference table, kept separate from live runs).

3. **Frontend Workbench (`frontend/`)**
   - Pure HTML5, CSS3, Vanilla JS, and Chart.js (CDN).
   - 6 sections: **Overview**, **Live Simulation** (interactive circular table supporting `5, 10, 20, 40, 80` up to `120` philosophers with zoom/pan and node inspector), **Algorithm Comparison**, **Performance Analytics & Starvation Verification**, **Event Logs**, and **OS Concepts & Proof**.

---

## Platform & POSIX Compatibility Note (Linux vs. Windows)

POSIX Pthreads (`<pthread.h>`) and POSIX unnamed semaphores (`<semaphore.h>`, `sem_init`, `sem_wait`, `sem_post`) are **native Unix/Linux kernel and libc interfaces**.

- **Recommended / Primary Target: Native Linux (Ubuntu / Kali Linux / Debian)**
  - Uses native glibc NPTL (`libpthread`) and Linux `futex`-backed semaphores/mutexes, plus native AddressSanitizer (`make asan`) and ThreadSanitizer (`make tsan`).
- **Windows Note:**
  - Native Windows MSVC/Win32 does **not** ship POSIX `<pthread.h>` or `<semaphore.h>`.
  - On Windows, this project compiles and runs through **MSYS2 MinGW64** (`winpthreads` compatibility wrapper) or **WSL2 (Ubuntu)**, which maps POSIX calls onto Win32 primitives. Thread scheduling latencies and fairness ratios will differ from native Linux kernel NPTL scheduling and single-core Evaluation-1 runs.

---

## Quick Start (Ubuntu / Kali Linux — Recommended)

### 1. Prerequisites
```bash
sudo apt update
sudo apt install -y build-essential python3 python3-venv python3-pip
```

### 2. Compile the C Simulation Engine
```bash
make
# Optional sanitizer builds on Linux:
# make asan
# make tsan
```

### 3. Set Up Python Virtual Environment & Launch
```bash
python3 -m venv .venv
.venv/bin/pip install -r api/requirements.txt
.venv/bin/python api/app.py
```

Open **http://127.0.0.1:5000** in your browser.

---

## Quick Start (Windows via MSYS2 MinGW64)

1. Ensure `C:\msys64\mingw64\bin` (GCC + `mingw32-make`) is on `PATH`.
2. Build the C binary:
   ```powershell
   mingw32-make
   ```
3. Create venv, install Flask, and run:
   ```powershell
   python -m venv .venv
   .venv\Scripts\pip install -r api\requirements.txt
   .venv\Scripts\python api\app.py
   ```
4. Open **http://127.0.0.1:5000**.

---

## Running CLI Simulation & Automated Tests

```bash
# Run C engine verification suite (sweeps N=5..80 + pause/step/stop invariants)
.venv/bin/python tests/verify_engine.py

# Run Flask API + C integration test suite
.venv/bin/python tests/test_api_and_e2e.py

# Or run the bash suite on Linux
bash tests/run_tests.sh
```

Direct C CLI example:
```bash
./backend/dp_sim --algo chandy_misra --philosophers 20 --mode duration \
  --duration-ms 1500 --think-us 200 --eat-us 200 --starvation-ms 50 \
  --log-csv data/logs/run_cm_20.csv --summary-json data/logs/run_cm_20.json
```
