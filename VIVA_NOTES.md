# Viva Preparation Notes — OS-B8-PRJ-04

**Student:** Aashray Galav (`BT-CSE-SPZ-CSF-III-B8`, Sem III)  
**Title:** Custom Solution and Starvation Verification of the Dining Philosophers using Resource Hierarchies vs. Chandy-Misra

---

## 1. Two-Minute Project Pitch
"Our project implements and compares two deadlock-free Dining Philosophers synchronization algorithms in real C11 using POSIX Pthreads, semaphores, mutexes, and condition variables, visualized through a lightweight Flask and HTML/JS workbench. While both algorithms prevent circular wait and deadlock, **Dijkstra's Resource Hierarchy** leaves wakeup ordering to the OS semaphore scheduler—allowing starvation-like imbalance under heavy contention—whereas **Chandy-Misra** uses a dirty/clean fork token protocol with an invariant acyclic priority DAG to distribute meals evenly."

---

## 2. How the Two Algorithms Work in Code

### Strategy A — Dijkstra's Resource Hierarchy (`backend/resource_hierarchy.c`)
- **Resources:** `sem_t forks[N]` initialized to `1` via `sem_init(&forks[i], 0, 1)`.
- **Asymmetric Ordering:** Philosopher `i` needs `left = i` and `right = (i + 1) % N`. It computes:
  - `first = min(left, right)`
  - `second = max(left, right)`
  - Notice `P0..P_{N-2}` take `left` then `right`, while `P_{N-1}` reverses (`0` then `N-1`).
- **Why Deadlock is Impossible:** Any thread holding `a` and waiting for `b` satisfies `a < b`. A circular wait cycle `f_0 < f_1 < ... < f_0` is impossible.
- **Why Starvation is Still Possible:** `sem_wait()` offers no fairness guarantee on which blocked thread wakes first; fast neighbors can repeatedly grab shared forks.

### Strategy B — Chandy-Misra (`backend/chandy_misra.c`)
- **Resources:** `cm_fork_t` protected by `pthread_mutex_t mtx` and `pthread_cond_t cond`, storing `owner`, `dirty`, `request_by`, and `owner_eating`.
- **Initial Acyclic Setup:** Fork `f` sits between `u = (f - 1 + N) % N` and `v = f`, initialized `dirty = true` and owned by `min(u, v)`.
- **Protocol:**
  1. If missing fork `f` is **dirty** and holder is not eating (`!owner_eating`), clean `f` and transfer ownership immediately.
  2. Otherwise set `request_by = phil_id` and wait on `pthread_cond_wait(&fk->cond, &fk->mtx)`.
  3. Before entering `EATING`, lock both forks in strictly ascending ID order (`lo < hi`) and atomically verify both are still owned by `id`, setting `owner_eating = true`.
  4. After eating, mark both forks `dirty = true`, `owner_eating = false`, and immediately clean+transfer any fork with `request_by != -1` via `pthread_cond_broadcast`.
- **Shared-Memory Adaptation Note:** Original Chandy-Misra (1984) passes asynchronous messages across distributed nodes. Here, multiple Pthreads share memory inside one process, so per-fork mutexes + `lo < hi` lock ordering simulate atomic token ownership transfers safely without internal mutex deadlock.

---

## 3. Common Viva Questions & Answers

1. **Q: Why does Python exist if threads run in C?**  
   **A:** Python (Flask) is strictly a local HTTP/SSE bridge. It launches the compiled `dp_sim` C executable via `subprocess` and streams its JSON output to the browser. All threads, locks, timings, and CSV logs execute natively in C.

2. **Q: Does changing the frontend "Visualization Speed" slider change benchmark throughput?**  
   **A:** No. Visualization speed only paces the frontend's SVG frame playback queue. C thread execution and `CLOCK_MONOTONIC` wait timings are completely independent.

3. **Q: Why use `CLOCK_MONOTONIC` instead of `gettimeofday` / `CLOCK_REALTIME` for wait times?**  
   **A:** `CLOCK_REALTIME` can jump backward or forward if NTP adjusts the wall clock. `CLOCK_MONOTONIC` strictly measures elapsed duration, which is mandatory for accurate wait-queue and throughput measurements.

4. **Q: Does passing our Starvation Verification (`PASS`) mathematically prove the algorithm is starvation-free?**  
   **A:** No! A finite simulation only provides empirical evidence for that specific thread schedule, load, and threshold. Mathematical starvation freedom comes from Chandy-Misra's invariant acyclic priority graph and dirty-fork yielding protocol (under fair wakeup assumptions).

5. **Q: How did you prevent deadlocks inside Chandy-Misra's own C mutexes?**  
   **A:** Whenever checking both forks simultaneously or finishing a meal, we always lock `lo = min(left, right)` before `hi = max(left, right)`, and we never hold a second mutex while sleeping in `pthread_cond_wait`.

6. **Q: How does cooperative shutdown avoid thread leaks?**  
   **A:** Main sets `RUN_STOPPING`, wakes blocked threads (`rh_wake_all` posts semaphores; `cm_wake_all` broadcasts condition variables), joins every thread with `pthread_join()`, verifies resource invariants, and only then calls `sem_destroy` / `pthread_mutex_destroy`.
