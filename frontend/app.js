/*
 * Main Frontend Application Controller.
 * Connects to the Flask API bridge using SSE (/api/sim/stream) + fetch endpoints.
 */
(() => {
  const VIEW_META = {
    overview: {
      title: "Overview Dashboard",
      subtitle: "POSIX Pthreads Synchronization & Starvation Verification Workbench",
    },
    simulator: {
      title: "Live Dining Philosophers Simulator",
      subtitle: "Real-time C thread state, fork ownership & dirty/clean token visualization",
    },
    comparison: {
      title: "Algorithm Comparison",
      subtitle: "Side-by-side empirical benchmarking vs. Evaluation-1 reference baseline",
    },
    analytics: {
      title: "Performance Analytics & Starvation Verification",
      subtitle: "Monotonic wait timings, Jain fairness index & evidence-based audit",
    },
    logs: {
      title: "Real-Time & Exportable Event Logs",
      subtitle: "Timestamped C thread events with category filters and CSV download",
    },
    concepts: {
      title: "OS Concepts & Deadlock-Freedom Proofs",
      subtitle: "Formal arguments and 19 operating system concepts mapped to C source code",
    },
  };

  const OS_CONCEPTS = [
    {
      name: "Process vs Thread",
      def: "A process is an isolated program instance with its own virtual address space; a thread is a lightweight execution unit inside a process sharing heap and global memory.",
      where: "One OS process (`dp_sim`) spawns N philosopher threads sharing fork arrays.",
      example: "All N philosophers read and update shared fork ownership without IPC sockets.",
      code: "main() in backend/main.c spawns N Pthreads in one process.",
    },
    {
      name: "Pthreads (POSIX Threads)",
      def: "The IEEE POSIX standard C API (`<pthread.h>`) for creating, synchronizing, and joining threads.",
      where: "Used to manage every philosopher thread, control thread, and snapshot thread.",
      example: "Creating 80 concurrent philosopher threads and waiting for all of them to finish.",
      code: "pthread_create() & pthread_join() in backend/main.c.",
    },
    {
      name: "Concurrency",
      def: "Multiple tasks making overlapping progress in time, even on a single CPU core via time-slicing.",
      where: "When N=80 threads run on fewer CPU cores (like the Evaluation-1 single-core run).",
      example: "80 philosopher threads alternating between thinking, waiting, and eating.",
      code: "rh_philosopher_thread() & cm_philosopher_thread().",
    },
    {
      name: "Parallelism",
      def: "Simultaneous physical execution of multiple threads across multiple CPU cores at the exact same instant.",
      where: "Non-adjacent philosophers (e.g., P0 and P2) eating at the exact same time on multi-core CPUs.",
      example: "Up to floor(N/2) philosophers can hold non-overlapping fork pairs in parallel.",
      code: "Independent per-fork semaphores/mutexes allow parallel meals.",
    },
    {
      name: "Critical Section",
      def: "A code segment accessing shared resources that must not be executed concurrently by conflicting threads.",
      where: "The eating phase where a philosopher uses its two adjacent forks (and fork state updates).",
      example: "Updating `fork[f].owner` and eating while holding `F_i` and `F_{(i+1)%N}`.",
      code: "EATING section in resource_hierarchy.c and chandy_misra.c.",
    },
    {
      name: "Mutual Exclusion",
      def: "Guaranteeing that at most one thread uses a shared fork (or modifies a shared variable) at any instant.",
      where: "Every fork is held by at most one philosopher; stats/logs are protected by mutexes.",
      example: "P0 and P1 can never hold F1 simultaneously.",
      code: "Binary semaphores (sem_init(..., 1)) and cm_fork_t.mtx.",
    },
    {
      name: "Semaphore",
      def: "A synchronization counter supporting atomic wait (`sem_wait`, decrement/block) and post (`sem_post`, increment/wake).",
      where: "Represents each fork in Strategy A (Dijkstra's Resource Hierarchy).",
      example: "Fork F2 starts at value 1; P1 calls sem_wait(F2) -> 0, blocking P2 until sem_post(F2).",
      code: "sem_init, sem_wait, sem_post in backend/resource_hierarchy.c.",
    },
    {
      name: "Mutex (Mutual Exclusion Lock)",
      def: "An ownership-based binary lock where only the locking thread unlocks the protected shared state.",
      where: "Protects fork metadata (`owner, dirty, request_by`), per-philosopher stats, and log buffers.",
      example: "P1 locks `forks[f].mtx` before checking `dirty` and transferring ownership.",
      code: "pthread_mutex_lock / unlock in backend/chandy_misra.c & philosopher.c.",
    },
    {
      name: "Condition Variable",
      def: "A queue allowing threads to sleep atomically while releasing a mutex until another thread signals a state change.",
      where: "Waiting for a clean or currently-used fork in Chandy-Misra, and cooperative Pause/Step.",
      example: "P2 waits on `forks[2].cond` until P1 finishes eating and broadcasts availability.",
      code: "pthread_cond_wait & pthread_cond_broadcast in chandy_misra.c.",
    },
    {
      name: "Race Condition",
      def: "A concurrency bug where program correctness depends on unpredictable thread interleavings over unsynchronized shared state.",
      where: "Prevented by locking per-fork mutexes in `lo < hi` order and per-philosopher `stat_mtx`.",
      example: "Without `lo < hi` verification, P0 could lose a dirty fork between acquiring F0 and F1.",
      code: "Two-fork atomic verification in cm_philosopher_thread() (chandy_misra.c).",
    },
    {
      name: "Deadlock",
      def: "A permanent standstill where a set of threads waits indefinitely for resources held by each other.",
      where: "Avoided by both Strategy A (fork numbering) and Strategy B (acyclic dirty/clean DAG).",
      example: "Naive left-then-right locking deadlocks if P0..P4 all hold left forks and wait for right.",
      code: "Deadlock watchdog in main.c verifies 0 deadlocks during execution.",
    },
    {
      name: "Starvation",
      def: "A liveness failure where the system makes progress overall, but one thread waits indefinitely due to repeated overtaking.",
      where: "Observed as high max/min ratios in Resource Hierarchy; mitigated by Chandy-Misra.",
      example: "Two fast neighbors repeatedly re-acquiring a semaphore while a slower thread waits.",
      code: "Starvation metrics & verification in backend/statistics.c.",
    },
    {
      name: "Circular Wait",
      def: "One of the four Coffman conditions for deadlock: a closed chain of threads each holding one resource and waiting for the next.",
      where: "Broken globally in Resource Hierarchy because `first < second` forbids descending waits.",
      example: "P4 requests F0 before F4 instead of F4 before F0, breaking the ring.",
      code: "first = min(left, right); second = max(left, right) in resource_hierarchy.c.",
    },
    {
      name: "Resource Allocation",
      def: "The OS policy deciding which competing thread receives a limited resource at a given moment.",
      where: "Assigning forks F0..F_{N-1} to philosophers P0..P_{N-1} under contention.",
      example: "Chandy-Misra allocates dirty idle forks immediately to requesting neighbors.",
      code: "cm_ensure_fork() and rh_philosopher_thread().",
    },
    {
      name: "Resource Hierarchy",
      def: "Assigning a strict global numerical rank to every resource and forcing acquisition in strictly ascending order.",
      where: "Strategy A: forks numbered 0..N-1 acquired via `sem_wait(lo)` then `sem_wait(hi)`.",
      example: "P4 (adjacent to F4, F0) acquires F0 first, then F4.",
      code: "backend/resource_hierarchy.c.",
    },
    {
      name: "Thread Scheduling",
      def: "Kernel decisions selecting which runnable thread receives CPU time and in what order blocked threads wake.",
      where: "OS scheduler wakes semaphore waiters in Resource Hierarchy non-deterministically, causing meal spread.",
      example: "Under heavy contention at N=80, Linux/Windows scheduler wake order skews Hierarchy fairness.",
      code: "OS kernel pthread scheduling across threads created in main.c.",
    },
    {
      name: "Context Switching",
      def: "Saving a thread's CPU registers/stack pointer and restoring another thread's execution state.",
      where: "Triggered whenever a philosopher blocks in `sem_wait`, `pthread_cond_wait`, or `nanosleep`.",
      example: "More signalling in Chandy-Misra causes slightly higher context-switch overhead than Hierarchy.",
      code: "Blocking synchronization points in resource_hierarchy.c & chandy_misra.c.",
    },
    {
      name: "Throughput",
      def: "Rate of completed work units per unit time (`Total Meals / Active Elapsed Seconds`).",
      where: "Evaluated in real time on the simulator telemetry bar and in Analytics/Comparison charts.",
      example: "Resource Hierarchy often reaches higher throughput due to minimal semaphore overhead.",
      code: "statistics_compute() in backend/statistics.c.",
    },
    {
      name: "Fairness (Jain's Index)",
      def: "Quantitative equality measure `J = (Σx_i)^2 / (N · Σx_i^2)` ranging from `1/N` (worst) to `1.000` (equal service).",
      where: "Computed continuously on live snapshots and in final starvation verification reports.",
      example: "Chandy-Misra stays near `J ≈ 0.99–1.00` while Resource Hierarchy drops under contention.",
      code: "jains_fairness_index calculation in backend/statistics.c.",
    },
  ];

  const simView = new window.SimulatorView();
  const chartsMgr = new window.ChartsManager();

  const state = {
    activeView: "overview",
    status: "idle",
    latestSnapshot: null,
    latestSummary: null,
    runHistory: [],
    lastComparison: null,
    events: [],
    lastSeqSeen: 0,
    eventSource: null,
    proofAStep: 1,
    proofBStep: 1,
  };

  // ---------- Helpers ----------
  function showAlert(msg) {
    if (!msg) return;
    console.error("[Lab Notice]", msg);
    const errEl = document.getElementById("sim-form-error");
    if (errEl && state.activeView === "simulator") {
      errEl.textContent = msg;
      errEl.hidden = false;
    }
    const statusText = document.getElementById("engine-health-text");
    if (statusText && msg.toLowerCase().includes("flask")) {
      statusText.textContent = "Backend Offline";
    }
  }

  function hideAlert() {
    const errEl = document.getElementById("sim-form-error");
    if (errEl) errEl.hidden = true;
  }

  async function apiFetch(url, opts = {}) {
    const res = await fetch(url, opts);
    const contentType = res.headers.get("content-type") || "";
    const data = contentType.includes("application/json") ? await res.json() : await res.text();
    if (!res.ok) {
      const errMsg = (data && data.error) ? data.error : `HTTP ${res.status}`;
      throw new Error(errMsg);
    }
    return data;
  }

  function algoLabel(algo) {
    return algo === "chandy_misra" ? "Chandy-Misra" : "Resource Hierarchy";
  }

  // ---------- Navigation ----------
  function switchView(viewName, focusTitle = false) {
    state.activeView = viewName;
    document.querySelectorAll(".view-panel").forEach((sec) => {
      sec.classList.toggle("is-active", sec.id === `view-${viewName}`);
    });
    document.querySelectorAll(".nav-btn").forEach((btn) => {
      const active = btn.dataset.view === viewName;
      btn.classList.toggle("is-active", active);
      if (active) btn.setAttribute("aria-current", "page");
      else btn.removeAttribute("aria-current");
    });

    const meta = VIEW_META[viewName] || VIEW_META.overview;
    const h1 = document.getElementById("page-title");
    h1.textContent = meta.title;
    document.getElementById("page-subtitle").textContent = meta.subtitle;
    document.title = `${meta.title} | Dining Philosophers OS Lab`;
    if (focusTitle) h1.focus();

    if (viewName === "analytics") renderAnalyticsView();
    if (viewName === "logs") renderLogsTable();
  }

  // ---------- Header & Overview Sync ----------
  function updateHeaderAndOverview() {
    const st = state.status;
    const snap = state.latestSnapshot;
    const sum = state.latestSummary;
    const data = snap || sum;

    const dot = document.getElementById("header-status-dot");
    dot.className = "status-dot";
    if (st === "running") dot.classList.add("is-running");
    else if (st === "paused") dot.classList.add("is-paused");
    else if (st === "error") dot.classList.add("is-error");
    else if (st === "completed") dot.classList.add("is-completed");

    document.getElementById("header-status-text").textContent = st.toUpperCase();
    document.getElementById("header-algo-chip").textContent = `Strategy: ${data ? algoLabel(data.algo) : "—"}`;
    const nVal = data ? (data.n ?? data.num_philosophers) : null;
    document.getElementById("header-n-chip").textContent = `Threads: ${nVal ?? "—"}`;

    // Overview KPIs strictly from real backend data
    document.getElementById("kpi-status").textContent = st.toUpperCase();
    document.getElementById("overview-empty-notice").hidden = Boolean(data);

    if (!data) {
      ["kpi-algo", "kpi-n", "kpi-meals", "kpi-active-threads", "kpi-eating", "kpi-waiting", "kpi-avg-wait", "kpi-jain"].forEach((id) => {
        document.getElementById(id).textContent = "—";
      });
      document.getElementById("kpi-deadlock").textContent = "Awaiting Run";
      document.getElementById("overview-run-tag").textContent = "Awaiting execution";
      return;
    }

    const totalMeals = data.total_meals ?? 0;
    const meanWait = data.mean_wait_ms ?? 0;
    const jain = snap ? snap.jain : sum.jains_fairness_index;
    const dead = data.deadlock_detected;

    let eatingCount = 0;
    let waitingCount = 0;
    let activeThreads = 0;
    if (snap && snap.philosophers) {
      snap.philosophers.forEach((p) => {
        if (p.state !== "DONE") activeThreads++;
        if (p.state === "EATING") eatingCount++;
        if (p.state === "WAITING" || p.state === "HUNGRY") waitingCount++;
      });
    } else if (st === "completed") {
      activeThreads = 0;
    }

    document.getElementById("kpi-algo").textContent = algoLabel(data.algo);
    document.getElementById("kpi-n").textContent = `${nVal} / ${nVal}`;
    document.getElementById("kpi-meals").textContent = Number(totalMeals).toLocaleString();
    document.getElementById("kpi-active-threads").textContent = `${activeThreads}`;
    document.getElementById("kpi-eating").textContent = `${eatingCount}`;
    document.getElementById("kpi-waiting").textContent = `${waitingCount}`;
    document.getElementById("kpi-avg-wait").textContent = `${Number(meanWait).toFixed(3)} ms`;
    document.getElementById("kpi-jain").textContent = totalMeals > 0 ? Number(jain).toFixed(4) : "—";
    document.getElementById("kpi-deadlock").textContent = dead ? "DEADLOCK DETECTED" : "No Deadlock Observed";
    document.getElementById("kpi-deadlock").className = `kpi-value ${dead ? "accent-amber" : "accent-green"}`;
    document.getElementById("overview-run-tag").textContent = `${algoLabel(data.algo)} · N=${nVal}`;
  }

  // ---------- Simulator Controls & Form ----------
  function syncSimControlButtons() {
    const running = state.status === "running";
    const paused = state.status === "paused";
    const active = running || paused || state.status === "stopping";

    document.getElementById("btn-sim-start").disabled = active;
    document.getElementById("btn-sim-pause").disabled = !running;
    document.getElementById("btn-sim-resume").disabled = !paused;
    document.getElementById("btn-sim-step").disabled = !paused;
    document.getElementById("btn-sim-stop").disabled = !active;
    document.getElementById("cfg-n").disabled = active;
    document.getElementById("cfg-algo").disabled = active;
    document.querySelectorAll(".chip-btn").forEach((b) => { b.disabled = active; });
  }

  function updateProtocolExplainer() {
    const algo = document.getElementById("cfg-algo").value;
    const box = document.getElementById("sim-protocol-desc");
    box.textContent = "";
    if (algo === "chandy_misra") {
      box.append("In Chandy-Misra, each fork has an owner and a Dirty/Clean state. A hungry philosopher requests missing forks; idle dirty forks are cleaned and transferred immediately, while clean forks stay with the holder until after it eats.");
    } else {
      box.append("In Dijkstra's Resource Hierarchy, forks are numbered 0..N-1. Each philosopher Pi acquires min(i, (i+1)%N) first via sem_wait, then max(i, (i+1)%N), breaking circular wait.");
    }
  }

  function updateSimulatorTelemetry(snap) {
    if (!snap) return;
    document.getElementById("sim-elapsed").textContent = `${(snap.elapsed_ms / 1000).toFixed(2)} s`;
    document.getElementById("sim-meals").textContent = `${snap.total_meals}`;
    document.getElementById("sim-throughput").textContent = `${snap.throughput.toFixed(1)} /s`;
    document.getElementById("sim-mean-wait").textContent = `${snap.mean_wait_ms.toFixed(2)} ms`;
    document.getElementById("sim-jain").textContent = snap.total_meals > 0 ? snap.jain.toFixed(4) : "—";
    if (snap.algo === "chandy_misra") {
      document.getElementById("sim-ops-label").textContent = "Fork Transfers";
      document.getElementById("sim-ops-val").textContent = `${snap.transfers}`;
    } else {
      document.getElementById("sim-ops-label").textContent = "Acquisitions";
      document.getElementById("sim-ops-val").textContent = `${snap.acquisitions}`;
    }
  }

  function appendLiveEvents(batch) {
    if (!batch || batch.length === 0) return;
    const feed = document.getElementById("live-event-feed");
    const empty = feed.querySelector(".event-empty");
    if (empty) empty.remove();

    const newOnes = [];
    batch.forEach((ev) => {
      if (ev.seq <= state.lastSeqSeen) return;
      state.lastSeqSeen = ev.seq;
      state.events.push(ev);
      if (state.events.length > 5000) state.events.shift();
      newOnes.push(ev);
    });

    // Append up to 25 most recent per tick to keep DOM fast
    newOnes.slice(-25).forEach((ev) => {
      const li = document.createElement("li");
      li.className = `evt-${ev.event_type}`;
      const actor = ev.phil_id >= 0 ? `P${ev.phil_id}` : "SYS";
      const fk = ev.fork_id >= 0 ? ` F${ev.fork_id}` : "";
      const peer = ev.peer_id >= 0 ? ` ↔ P${ev.peer_id}` : "";
      li.textContent = `[${ev.wall_time}] ${actor} ${ev.event_type}${fk}${peer} — ${ev.detail}`;
      feed.appendChild(li);
    });
    while (feed.children.length > 80) {
      feed.removeChild(feed.firstElementChild);
    }
    feed.scrollTop = feed.scrollHeight;

    if (state.activeView === "logs") {
      renderLogsTable();
    }
  }

  function buildConfigFromForm() {
    const algo = document.getElementById("cfg-algo").value;
    const n = Number(document.getElementById("cfg-n").value);
    const mode = document.querySelector('input[name="mode"]:checked').value;
    const durationMs = Number(document.getElementById("cfg-duration-ms").value);
    const targetMeals = Number(document.getElementById("cfg-target-meals").value);
    const thinkMs = Number(document.getElementById("cfg-think-ms").value);
    const eatMs = Number(document.getElementById("cfg-eat-ms").value);
    const randomThink = document.getElementById("cfg-random-think").checked;
    const starveMs = Number(document.getElementById("cfg-starve-ms").value);

    if (!Number.isInteger(n) || n < 2 || n > 120) {
      throw new Error("Philosopher count N must be an integer between 2 and 120.");
    }
    if (mode === "duration" && (Number.isNaN(durationMs) || durationMs < 100 || durationMs > 120000)) {
      throw new Error("Duration must be between 100 and 120,000 ms.");
    }
    if (mode === "meals" && (!Number.isInteger(targetMeals) || targetMeals < 1 || targetMeals > 10000)) {
      throw new Error("Target meals per philosopher must be an integer between 1 and 10,000.");
    }
    if (Number.isNaN(thinkMs) || thinkMs < 0 || thinkMs > 3000 || Number.isNaN(eatMs) || eatMs < 0 || eatMs > 3000) {
      throw new Error("Think and Eat times must be between 0 and 3000 ms.");
    }
    if (Number.isNaN(starveMs) || starveMs <= 0) {
      throw new Error("Starvation warning threshold must be a positive number (ms).");
    }

    return {
      algo,
      num_philosophers: n,
      mode,
      duration_ms: Math.round(durationMs),
      target_meals: Math.round(targetMeals),
      think_us: Math.round(thinkMs * 1000),
      eat_us: Math.round(eatMs * 1000),
      random_think: randomThink,
      starvation_threshold_ms: starveMs,
      snapshot_ms: 60,
    };
  }

  // ---------- SSE Stream ----------
  function connectStream() {
    if (state.eventSource) {
      state.eventSource.close();
    }
    const es = new EventSource("/api/sim/stream");
    state.eventSource = es;

    es.addEventListener("status", (e) => {
      const payload = JSON.parse(e.data);
      state.status = payload.status || "idle";
      if (payload.latest_snapshot) {
        state.latestSnapshot = payload.latest_snapshot;
        simView.enqueueSnapshot(payload.latest_snapshot);
        updateSimulatorTelemetry(payload.latest_snapshot);
      }
      if (payload.summary) {
        state.latestSummary = payload.summary;
      }
      if (payload.error) {
        showAlert(`C Simulation Engine Error: ${payload.error}`);
      }
      syncSimControlButtons();
      updateHeaderAndOverview();
    });

    es.addEventListener("snapshot", (e) => {
      const snap = JSON.parse(e.data);
      state.latestSnapshot = snap;
      state.status = snap.run_mode === "paused" ? "paused" : (snap.run_mode === "stopping" ? "stopping" : "running");
      simView.enqueueSnapshot(snap);
      updateSimulatorTelemetry(snap);
      appendLiveEvents(snap.events || []);
      syncSimControlButtons();
      updateHeaderAndOverview();
    });

    es.addEventListener("control", (e) => {
      const msg = JSON.parse(e.data);
      if (msg.action === "paused") state.status = "paused";
      if (msg.action === "resumed") state.status = "running";
      if (msg.action === "stopping") state.status = "stopping";
      syncSimControlButtons();
      updateHeaderAndOverview();
    });

    es.addEventListener("complete", (e) => {
      const summary = JSON.parse(e.data);
      state.status = "completed";
      state.latestSummary = summary;
      state.runHistory.unshift(summary);
      state.runHistory = state.runHistory.slice(0, 40);

      const banner = document.getElementById("sim-complete-banner");
      document.getElementById("sim-complete-title").textContent =
        `Completed (${summary.verification_status}) — ${algoLabel(summary.algo)} · N=${summary.num_philosophers}`;
      document.getElementById("sim-complete-desc").textContent =
        `${summary.total_meals.toLocaleString()} meals in ${summary.elapsed_sec.toFixed(2)}s ` +
        `(${summary.throughput_meals_per_sec.toFixed(1)} meals/s) · Mean wait ${summary.mean_wait_ms.toFixed(3)} ms · ` +
        `Jain ${summary.jains_fairness_index.toFixed(4)} · ${summary.verification_reason}`;
      banner.hidden = false;

      syncSimControlButtons();
      updateHeaderAndOverview();
      refreshRunsSelect();
      if (state.activeView === "analytics") renderAnalyticsView();
    });

    es.onerror = () => {
      // EventSource automatically retries; check health to give clear UX if server stopped
      fetch("/api/health").catch(() => {
        showAlert("Disconnected from local Flask API (http://127.0.0.1:5000). Start the Python server and refresh.");
      });
    };
  }

  // ---------- Comparison & Baseline ----------
  async function loadBaseline() {
    try {
      const data = await apiFetch("/api/baseline");
      const tbody = document.getElementById("baseline-tbody");
      tbody.textContent = "";
      (data.rows || []).forEach((row) => {
        const tr = document.createElement("tr");
        const cells = [
          `N = ${row.n}`,
          row.hierarchy.total_meals.toLocaleString(),
          `${row.hierarchy.min_meals} / ${row.hierarchy.max_meals}`,
          row.hierarchy.jain.toFixed(3),
          row.chandy_misra.total_meals.toLocaleString(),
          `${row.chandy_misra.min_meals} / ${row.chandy_misra.max_meals}`,
          row.chandy_misra.jain.toFixed(3),
        ];
        cells.forEach((txt, idx) => {
          const td = document.createElement(idx === 0 ? "th" : "td");
          if (idx === 0) td.setAttribute("scope", "row");
          td.className = "tabular";
          td.textContent = txt;
          tr.appendChild(td);
        });
        tbody.appendChild(tr);
      });
    } catch {
      // Handled gracefully by health check
    }
  }

  function renderComparison(cmp) {
    if (!cmp) return;
    state.lastComparison = cmp;
    document.getElementById("cmp-results-area").hidden = false;
    const rh = cmp.hierarchy;
    const cm = cmp.chandy_misra;
    const tbody = document.getElementById("cmp-measured-tbody");
    tbody.textContent = "";

    const rows = [
      ["Total Meals (avg)", rh.total_meals.toLocaleString(), cm.total_meals.toLocaleString()],
      ["Min / Max Meals", `${rh.min_meals} / ${rh.max_meals}`, `${cm.min_meals} / ${cm.max_meals}`],
      ["Mean Wait Time (ms)", rh.mean_wait_ms.toFixed(4), cm.mean_wait_ms.toFixed(4)],
      ["Max Wait Time (ms)", rh.max_wait_ms.toFixed(4), cm.max_wait_ms.toFixed(4)],
      ["Jain's Fairness Index", rh.jains_fairness_index.toFixed(5), cm.jains_fairness_index.toFixed(5)],
      ["Most / Least Served Ratio", rh.ratio_valid ? `${rh.max_min_ratio.toFixed(3)}x` : "N/A (0 min)", cm.ratio_valid ? `${cm.max_min_ratio.toFixed(3)}x` : "N/A (0 min)"],
      ["Throughput (meals/s)", rh.throughput_meals_per_sec.toFixed(2), cm.throughput_meals_per_sec.toFixed(2)],
      ["Deadlock Observed", rh.deadlock_detected ? "YES" : "No", cm.deadlock_detected ? "YES" : "No"],
      ["Starvation Verification", rh.verification_status, cm.verification_status],
    ];

    rows.forEach(([metric, v1, v2]) => {
      const tr = document.createElement("tr");
      const th = document.createElement("th");
      th.setAttribute("scope", "row");
      th.textContent = metric;
      const td1 = document.createElement("td");
      td1.className = "tabular";
      td1.textContent = v1;
      const td2 = document.createElement("td");
      td2.className = "tabular";
      td2.textContent = v2;
      tr.append(th, td1, td2);
      tbody.appendChild(tr);
    });

    chartsMgr.updateComparison(cmp);
  }

  // ---------- Analytics & Starvation Verification ----------
  function refreshRunsSelect() {
    const sel = document.getElementById("ana-run-select");
    const prev = sel.value;
    sel.textContent = "";
    state.runHistory.forEach((r, idx) => {
      const opt = document.createElement("option");
      opt.value = String(idx);
      opt.textContent = `${r.recorded_at || "Run"} · ${algoLabel(r.algo)} · N=${r.num_philosophers} · ${r.total_meals} meals [${r.verification_status}]`;
      sel.appendChild(opt);
    });
    if (prev && Number(prev) < state.runHistory.length) {
      sel.value = prev;
    }
  }

  function renderAnalyticsView() {
    if (state.runHistory.length === 0) {
      document.getElementById("ana-empty-state").hidden = false;
      document.getElementById("ana-content").hidden = true;
      return;
    }
    document.getElementById("ana-empty-state").hidden = true;
    document.getElementById("ana-content").hidden = false;

    const sel = document.getElementById("ana-run-select");
    const run = state.runHistory[Number(sel.value) || 0] || state.runHistory[0];

    document.getElementById("ana-total-meals").textContent = run.total_meals.toLocaleString();
    document.getElementById("ana-min-max").textContent = `${run.min_meals} / ${run.max_meals}`;
    document.getElementById("ana-mean-wait").textContent = `${run.mean_wait_ms.toFixed(4)} ms`;
    document.getElementById("ana-max-wait").textContent = `${run.max_wait_ms.toFixed(4)} ms`;
    document.getElementById("ana-jain").textContent = run.jains_fairness_index.toFixed(5);
    document.getElementById("ana-ratio").textContent = run.ratio_valid ? `${run.max_min_ratio.toFixed(3)}x` : "N/A (0 min)";
    document.getElementById("ana-throughput").textContent = `${run.throughput_meals_per_sec.toFixed(1)} /s`;
    document.getElementById("ana-max-gap").textContent = `${run.max_eat_gap_ms.toFixed(3)} ms`;

    if (run.csv_file) {
      document.getElementById("btn-dl-csv-ana").href = `/api/logs/csv?file=${encodeURIComponent(run.csv_file)}`;
    }

    const pill = document.getElementById("verify-status-pill");
    pill.textContent = run.verification_status;
    pill.className = `verdict-pill is-${run.verification_status.replace(" ", "-")}`;
    document.getElementById("verify-reason-text").textContent = run.verification_reason;

    const checksGrid = document.getElementById("verify-checks-grid");
    checksGrid.textContent = "";
    const checks = [
      ["1. Completed without deadlock", run.deadlock_detected ? "FAIL (Deadlock)" : "Observed: None"],
      ["2. Every philosopher ate", run.all_philosophers_ate ? "Yes (min > 0)" : "No (min = 0)"],
      ["3. Min / Max meal spread", `${run.min_meals} .. ${run.max_meals}`],
      ["4. Max wait vs threshold", `${run.max_wait_ms.toFixed(3)} ms vs ${run.starvation_threshold_ms} ms`],
      ["5. Threshold exceeded?", run.threshold_exceeded ? "YES (Warning)" : "No"],
      ["6. Jain fairness index", run.jains_fairness_index.toFixed(5)],
      ["7. Most / Least ratio", run.ratio_valid ? `${run.max_min_ratio.toFixed(3)}x` : "Undefined (0 min)"],
      ["8. C sync invariant violations", `${run.invariant_violations}`],
    ];
    checks.forEach(([k, v]) => {
      const box = document.createElement("div");
      box.className = "verify-item";
      const s1 = document.createElement("span");
      s1.className = "muted";
      s1.textContent = k;
      const s2 = document.createElement("strong");
      s2.className = "tabular";
      s2.textContent = v;
      box.append(s1, s2);
      checksGrid.appendChild(box);
    });

    const tbody = document.getElementById("ana-phil-tbody");
    tbody.textContent = "";
    (run.per_philosopher || []).forEach((p) => {
      const tr = document.createElement("tr");
      const cells = [
        `P${p.id}`,
        String(p.meals),
        p.total_wait_ms.toFixed(3),
        p.avg_wait_ms.toFixed(4),
        p.max_wait_ms.toFixed(4),
        p.max_eat_gap_ms.toFixed(4),
      ];
      cells.forEach((txt, i) => {
        const el = document.createElement(i === 0 ? "th" : "td");
        if (i === 0) el.setAttribute("scope", "row");
        el.className = "tabular";
        el.textContent = txt;
        tr.appendChild(el);
      });
      tbody.appendChild(tr);
    });

    chartsMgr.updateAnalytics(run, state.runHistory);
  }

  // ---------- Event Logs Page ----------
  function renderLogsTable() {
    const filter = document.getElementById("log-filter-type").value;
    const query = document.getElementById("log-search-text").value.trim().toLowerCase();
    const tbody = document.getElementById("logs-tbody");
    tbody.textContent = "";

    const filterSets = {
      thread: new Set(["THREAD_START", "THREAD_EXIT", "THINKING", "HUNGRY", "EATING"]),
      acquire: new Set(["ACQUIRE_FORK"]),
      release: new Set(["RELEASE_FORK", "DIRTY_FORK"]),
      waiting: new Set(["WAITING", "HUNGRY"]),
      transfer: new Set(["REQUEST_FORK", "CLEAN_FORK", "TRANSFER_FORK"]),
      error: new Set(["ERROR"]),
    };

    const allowed = filterSets[filter];
    let filtered = state.events.filter((ev) => {
      if (allowed && !allowed.has(ev.event_type)) return false;
      if (query) {
        const actor = ev.phil_id >= 0 ? `p${ev.phil_id}` : "sys";
        const fk = ev.fork_id >= 0 ? `f${ev.fork_id}` : "";
        const hay = `${actor} ${fk} ${ev.event_type} ${ev.detail} ${ev.state}`.toLowerCase();
        if (!hay.includes(query)) return false;
      }
      return true;
    });

    const totalFiltered = filtered.length;
    if (filtered.length > 400) {
      filtered = filtered.slice(-400);
    }

    document.getElementById("logs-count-badge").textContent =
      totalFiltered > 400 ? `Showing latest 400 of ${totalFiltered} matching events` : `${totalFiltered} events shown`;

    if (filtered.length === 0) {
      const tr = document.createElement("tr");
      const td = document.createElement("td");
      td.colSpan = 9;
      td.className = "muted";
      td.textContent = "No events match the current filter. Start a simulation or adjust your filter.";
      tr.appendChild(td);
      tbody.appendChild(tr);
      return;
    }

    filtered.slice().reverse().forEach((ev) => {
      const tr = document.createElement("tr");
      const vals = [
        String(ev.seq),
        ev.wall_time,
        ev.elapsed_ms.toFixed(2),
        ev.phil_id >= 0 ? `P${ev.phil_id}` : "SYS",
        ev.event_type,
        ev.fork_id >= 0 ? `F${ev.fork_id}` : "—",
        ev.peer_id >= 0 ? `P${ev.peer_id}` : "—",
        ev.state,
        ev.detail,
      ];
      vals.forEach((v) => {
        const td = document.createElement("td");
        td.textContent = v;
        tr.appendChild(td);
      });
      tbody.appendChild(tr);
    });
  }

  // ---------- Interactive Proof Diagrams & OS Concepts ----------
  function renderProofA() {
    const step = state.proofAStep;
    document.querySelectorAll("#proof-a-steps li").forEach((li, i) => {
      li.classList.toggle("is-active", i + 1 === step);
    });
    const svg = document.getElementById("svg-proof-a");
    const SVG_NS = "http://www.w3.org/2000/svg";
    svg.textContent = "";

    const title = document.createElementNS(SVG_NS, "text");
    title.setAttribute("x", "180"); title.setAttribute("y", "22");
    title.setAttribute("text-anchor", "middle");
    title.setAttribute("fill", "#2B5B84");
    title.setAttribute("font-size", "12");
    title.setAttribute("font-family", "var(--font-mono)");
    title.textContent = `Step ${step}/6: Strict Ascending Order (a < b)`;
    svg.appendChild(title);

    const nodes = [
      { label: "F0", x: 55, y: 95 },
      { label: "F1", x: 135, y: 95 },
      { label: "F2", x: 215, y: 95 },
      { label: "F3", x: 295, y: 95 },
    ];
    for (let i = 0; i < nodes.length - 1; i++) {
      const line = document.createElementNS(SVG_NS, "line");
      line.setAttribute("x1", String(nodes[i].x + 20));
      line.setAttribute("y1", "95");
      line.setAttribute("x2", String(nodes[i + 1].x - 20));
      line.setAttribute("y2", "95");
      line.setAttribute("stroke", step >= 3 ? "#10B981" : "#64748B");
      line.setAttribute("stroke-width", "2.5");
      svg.appendChild(line);

      const lt = document.createElementNS(SVG_NS, "text");
      lt.setAttribute("x", String((nodes[i].x + nodes[i + 1].x) / 2));
      lt.setAttribute("y", "85");
      lt.setAttribute("text-anchor", "middle");
      lt.setAttribute("fill", "#10B981");
      lt.setAttribute("font-size", "12");
      lt.textContent = "<";
      svg.appendChild(lt);
    }

    if (step >= 4) {
      const arc = document.createElementNS(SVG_NS, "path");
      arc.setAttribute("d", "M 295 118 Q 175 170 55 118");
      arc.setAttribute("fill", "none");
      arc.setAttribute("stroke", step >= 5 ? "#EF4444" : "#F59E0B");
      arc.setAttribute("stroke-width", "2");
      arc.setAttribute("stroke-dasharray", "5 4");
      svg.appendChild(arc);

      const cap = document.createElementNS(SVG_NS, "text");
      cap.setAttribute("x", "175"); cap.setAttribute("y", "168");
      cap.setAttribute("text-anchor", "middle");
      cap.setAttribute("fill", step >= 5 ? "#FCA5A5" : "#FBBF24");
      cap.setAttribute("font-size", "11");
      cap.textContent = step >= 5 ? "Cycle F3 < F0 Impossible! (P3 waits for F0 then F3)" : "Hypothetical cycle F0 < F1 < F2 < F3 < F0";
      svg.appendChild(cap);
    }

    nodes.forEach((n) => {
      const c = document.createElementNS(SVG_NS, "circle");
      c.setAttribute("cx", String(n.x)); c.setAttribute("cy", String(n.y));
      c.setAttribute("r", "18");
      c.setAttribute("fill", "#121620");
      c.setAttribute("stroke", "#7FA4D4");
      c.setAttribute("stroke-width", "2");
      svg.appendChild(c);
      const t = document.createElementNS(SVG_NS, "text");
      t.setAttribute("x", String(n.x)); t.setAttribute("y", "99");
      t.setAttribute("text-anchor", "middle");
      t.setAttribute("fill", "#F1F5F9");
      t.setAttribute("font-family", "var(--font-mono)");
      t.setAttribute("font-size", "12");
      t.textContent = n.label;
      svg.appendChild(t);
    });
  }

  function renderProofB() {
    const step = state.proofBStep;
    document.querySelectorAll("#proof-b-steps li").forEach((li, i) => {
      li.classList.toggle("is-active", i + 1 === step);
    });
    const svg = document.getElementById("svg-proof-b");
    const SVG_NS = "http://www.w3.org/2000/svg";
    svg.textContent = "";

    const title = document.createElementNS(SVG_NS, "text");
    title.setAttribute("x", "180"); title.setAttribute("y", "22");
    title.setAttribute("text-anchor", "middle");
    title.setAttribute("fill", "#2B5B84");
    title.setAttribute("font-size", "12");
    title.setAttribute("font-family", "var(--font-mono)");
    const captions = [
      "Step 1/6: Forks carry Dirty/Clean state",
      "Step 2/6: Priority edge u → v (u clean or v dirty)",
      "Step 3/6: Initial DAG: P2 → P1 → P0 (source P2)",
      "Step 4/6: Clean transfer keeps P2 → P1 intact",
      "Step 5/6: After eating, P2 dirties forks → becomes sink!",
      "Step 6/6: Acyclic DAG guarantees progress & bounded wait",
    ];
    title.textContent = captions[step - 1];
    svg.appendChild(title);

    const pts = [
      { label: "P2", x: 75, y: 95, role: step >= 5 ? "Sink (Dirty)" : "Source" },
      { label: "P1", x: 180, y: 95, role: "Middle" },
      { label: "P0", x: 285, y: 95, role: step >= 5 ? "Higher Prio" : "Sink (Dirty)" },
    ];

    const edges = step >= 5
      ? [[1, 0, "#34D399"], [2, 1, "#34D399"]] // P1 -> P2, P0 -> P1 after P2 eats & dirties
      : [[0, 1, "#2DD4BF"], [1, 2, "#2DD4BF"]];

    edges.forEach(([fromIdx, toIdx, color]) => {
      const a = pts[fromIdx];
      const b = pts[toIdx];
      const line = document.createElementNS(SVG_NS, "line");
      const dir = b.x > a.x ? 1 : -1;
      line.setAttribute("x1", String(a.x + dir * 24));
      line.setAttribute("y1", "95");
      line.setAttribute("x2", String(b.x - dir * 24));
      line.setAttribute("y2", "95");
      line.setAttribute("stroke", color);
      line.setAttribute("stroke-width", "3");
      svg.appendChild(line);

      const lbl = document.createElementNS(SVG_NS, "text");
      lbl.setAttribute("x", String((a.x + b.x) / 2));
      lbl.setAttribute("y", "82");
      lbl.setAttribute("text-anchor", "middle");
      lbl.setAttribute("fill", color);
      lbl.setAttribute("font-size", "12");
      lbl.textContent = dir > 0 ? "prio →" : "← prio";
      svg.appendChild(lbl);
    });

    pts.forEach((p) => {
      const c = document.createElementNS(SVG_NS, "circle");
      c.setAttribute("cx", String(p.x)); c.setAttribute("cy", String(p.y));
      c.setAttribute("r", "20");
      c.setAttribute("fill", "#121620");
      c.setAttribute("stroke", "#2DD4BF");
      c.setAttribute("stroke-width", "2");
      svg.appendChild(c);
      const t = document.createElementNS(SVG_NS, "text");
      t.setAttribute("x", String(p.x)); t.setAttribute("y", "99");
      t.setAttribute("text-anchor", "middle");
      t.setAttribute("fill", "#F1F5F9");
      t.setAttribute("font-family", "var(--font-mono)");
      t.setAttribute("font-size", "12");
      t.textContent = p.label;
      svg.appendChild(t);

      const sub = document.createElementNS(SVG_NS, "text");
      sub.setAttribute("x", String(p.x)); sub.setAttribute("y", "134");
      sub.setAttribute("text-anchor", "middle");
      sub.setAttribute("fill", "#94A3B8");
      sub.setAttribute("font-size", "10");
      sub.textContent = p.role;
      svg.appendChild(sub);
    });
  }

  function renderConcepts(filterText = "") {
    const grid = document.getElementById("concepts-grid");
    grid.textContent = "";
    const q = filterText.trim().toLowerCase();
    OS_CONCEPTS.filter((c) => {
      if (!q) return true;
      return `${c.name} ${c.def} ${c.where} ${c.code}`.toLowerCase().includes(q);
    }).forEach((c) => {
      const card = document.createElement("article");
      card.className = "concept-card";

      const h3 = document.createElement("h3");
      h3.textContent = c.name;

      const p1 = document.createElement("p");
      const b1 = document.createElement("strong"); b1.textContent = "Definition: ";
      p1.append(b1, c.def);

      const p2 = document.createElement("p");
      const b2 = document.createElement("strong"); b2.textContent = "In this project: ";
      p2.append(b2, c.where);

      const p3 = document.createElement("p");
      const b3 = document.createElement("strong"); b3.textContent = "Example: ";
      p3.append(b3, c.example);

      const p4 = document.createElement("p");
      const b4 = document.createElement("strong"); b4.textContent = "Source code: ";
      const codeEl = document.createElement("code");
      codeEl.textContent = c.code;
      p4.append(b4, codeEl);

      card.append(h3, p1, p2, p3, p4);
      grid.appendChild(card);
    });
  }

  // ---------- Event Wiring ----------
  function initEventListeners() {
    // Desktop + mobile nav buttons
    const mobileDrawer = document.getElementById("mobile-nav-dialog");
    const mobileOpen = document.getElementById("mobile-nav-open");
    const mobileClose = document.getElementById("mobile-nav-close");

    document.querySelectorAll(".nav-btn").forEach((btn) => {
      btn.addEventListener("click", () => {
        switchView(btn.dataset.view, true);
        if (mobileDrawer.open) {
          mobileDrawer.close();
          mobileOpen.setAttribute("aria-expanded", "false");
        }
      });
    });

    mobileOpen.addEventListener("click", () => {
      mobileDrawer.showModal();
      mobileOpen.setAttribute("aria-expanded", "true");
    });
    mobileClose.addEventListener("click", () => {
      mobileDrawer.close();
      mobileOpen.setAttribute("aria-expanded", "false");
    });

    // Overview buttons
    document.getElementById("btn-launch-sim").addEventListener("click", () => switchView("simulator", true));
    document.getElementById("btn-quick-compare").addEventListener("click", () => switchView("comparison", true));
    document.querySelectorAll(".quick-start-algo").forEach((btn) => {
      btn.addEventListener("click", () => {
        document.getElementById("cfg-algo").value = btn.dataset.algo;
        updateProtocolExplainer();
        simView.buildGeometry(Number(document.getElementById("cfg-n").value), btn.dataset.algo);
        switchView("simulator", true);
      });
    });

    // Simulator form controls
    const cfgAlgo = document.getElementById("cfg-algo");
    const cfgN = document.getElementById("cfg-n");
    const nDisplay = document.getElementById("n-display");

    const syncN = (val) => {
      const n = Math.max(2, Math.min(120, Number(val) || 5));
      cfgN.value = String(n);
      nDisplay.textContent = String(n);
      document.querySelectorAll(".chip-btn").forEach((b) => {
        b.classList.toggle("is-selected", Number(b.dataset.n) === n);
      });
      if (state.status === "idle" || state.status === "completed" || state.status === "error") {
        simView.buildGeometry(n, cfgAlgo.value);
      }
    };

    document.querySelectorAll(".chip-btn").forEach((btn) => {
      btn.addEventListener("click", () => syncN(btn.dataset.n));
    });
    cfgN.addEventListener("input", () => {
      const v = Number(cfgN.value);
      if (v >= 2 && v <= 120) syncN(v);
    });
    cfgAlgo.addEventListener("change", () => {
      updateProtocolExplainer();
      if (state.status === "idle" || state.status === "completed" || state.status === "error") {
        simView.buildGeometry(Number(cfgN.value), cfgAlgo.value);
      }
    });

    document.querySelectorAll('input[name="mode"]').forEach((r) => {
      r.addEventListener("change", () => {
        const isMeals = document.getElementById("mode-meals").checked;
        document.getElementById("wrap-duration").hidden = isMeals;
        document.getElementById("wrap-meals").hidden = !isMeals;
      });
    });

    const visSlider = document.getElementById("cfg-vis-speed");
    visSlider.addEventListener("input", () => {
      const v = Number(visSlider.value);
      document.getElementById("vis-speed-label").textContent = `${v.toFixed(2).replace(/\.00$/, ".0")}x`;
      if (!CSS.supports("accent-color", "auto")) {
        const pct = ((v - 0.25) / 3.75) * 100;
        visSlider.style.setProperty("--progress", `${pct}%`);
      }
      simView.setVisSpeed(v);
    });

    const setFeedPlaceholder = (text) => {
      const feed = document.getElementById("live-event-feed");
      feed.textContent = "";
      const li = document.createElement("li");
      li.className = "event-empty";
      li.textContent = text;
      feed.appendChild(li);
    };

    // Start simulation
    document.getElementById("sim-config-form").addEventListener("submit", async (e) => {
      e.preventDefault();
      const errEl = document.getElementById("sim-form-error");
      errEl.hidden = true;
      try {
        const cfg = buildConfigFromForm();
        simView.clearQueue();
        simView.buildGeometry(cfg.num_philosophers, cfg.algo);
        state.events = [];
        state.lastSeqSeen = 0;
        document.getElementById("sim-complete-banner").hidden = true;
        setFeedPlaceholder("Launching C threads…");
        await apiFetch("/api/sim/start", {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify(cfg),
        });
      } catch (err) {
        errEl.textContent = err.message;
        errEl.hidden = false;
      }
    });

    document.getElementById("btn-sim-pause").addEventListener("click", () => apiFetch("/api/sim/pause", { method: "POST" }).catch((e) => showAlert(e.message)));
    document.getElementById("btn-sim-resume").addEventListener("click", () => apiFetch("/api/sim/resume", { method: "POST" }).catch((e) => showAlert(e.message)));
    document.getElementById("btn-sim-step").addEventListener("click", () => apiFetch("/api/sim/step", { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify({ credits: 1 }) }).catch((e) => showAlert(e.message)));
    document.getElementById("btn-sim-stop").addEventListener("click", () => apiFetch("/api/sim/stop", { method: "POST" }).catch((e) => showAlert(e.message)));
    document.getElementById("btn-sim-reset").addEventListener("click", async () => {
      try {
        simView.clearQueue();
        await apiFetch("/api/sim/reset", { method: "POST" });
        state.events = [];
        state.lastSeqSeen = 0;
        state.latestSnapshot = null;
        document.getElementById("sim-complete-banner").hidden = true;
        setFeedPlaceholder("Waiting for simulation events from dp_sim…");
        simView.buildGeometry(Number(cfgN.value), cfgAlgo.value);
        updateSimulatorTelemetry({ elapsed_ms: 0, total_meals: 0, throughput: 0, mean_wait_ms: 0, jain: 0, acquisitions: 0, transfers: 0, algo: cfgAlgo.value });
        renderLogsTable();
      } catch (err) {
        showAlert(err.message);
      }
    });

    document.getElementById("btn-clear-live-feed").addEventListener("click", () => {
      setFeedPlaceholder("Feed cleared.");
    });
    document.getElementById("btn-goto-analytics").addEventListener("click", () => switchView("analytics", true));

    // Comparison form
    document.getElementById("compare-form").addEventListener("submit", async (e) => {
      e.preventDefault();
      const btn = document.getElementById("btn-run-compare");
      const msg = document.getElementById("cmp-status-msg");
      btn.disabled = true;
      msg.textContent = "Executing Strategy A & Strategy B in C engine (sequentially for fair CPU isolation)…";
      try {
        const payload = {
          num_philosophers: Number(document.getElementById("cmp-n").value),
          mode: "duration",
          duration_ms: Number(document.getElementById("cmp-duration").value),
          think_us: Number(document.getElementById("cmp-think-us").value),
          eat_us: Number(document.getElementById("cmp-eat-us").value),
          repeats: Number(document.getElementById("cmp-repeats").value),
          starvation_threshold_ms: Number(document.getElementById("cmp-starve-ms").value),
          random_think: true,
        };
        const res = await apiFetch("/api/compare", {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify(payload),
        });
        renderComparison(res);
        const runsResp = await apiFetch("/api/runs");
        state.runHistory = runsResp.runs || [];
        refreshRunsSelect();
        msg.textContent = `Comparison complete at ${res.executed_at} (${res.repeats} repeats averaged per algorithm).`;
      } catch (err) {
        msg.textContent = `Comparison failed: ${err.message}`;
        showAlert(err.message);
      } finally {
        btn.disabled = false;
      }
    });

    // Analytics run selector
    document.getElementById("ana-run-select").addEventListener("change", renderAnalyticsView);

    // Logs filters & clear
    document.getElementById("log-filter-type").addEventListener("change", renderLogsTable);
    document.getElementById("log-search-text").addEventListener("input", renderLogsTable);
    document.getElementById("btn-logs-refresh").addEventListener("click", async () => {
      try {
        const res = await apiFetch(`/api/sim/events?after_seq=${state.lastSeqSeen}&limit=1000`);
        appendLiveEvents(res.events || []);
        renderLogsTable();
      } catch (err) {
        showAlert(err.message);
      }
    });
    document.getElementById("btn-logs-clear").addEventListener("click", async () => {
      await apiFetch("/api/sim/clear-logs", { method: "POST" }).catch(() => {});
      state.events = [];
      state.lastSeqSeen = 0;
      renderLogsTable();
    });

    // Proof steppers & Concept search
    document.getElementById("btn-proof-a-next").addEventListener("click", () => {
      state.proofAStep = state.proofAStep >= 6 ? 1 : state.proofAStep + 1;
      renderProofA();
    });
    document.getElementById("btn-proof-a-reset").addEventListener("click", () => {
      state.proofAStep = 1;
      renderProofA();
    });
    document.getElementById("btn-proof-b-next").addEventListener("click", () => {
      state.proofBStep = state.proofBStep >= 6 ? 1 : state.proofBStep + 1;
      renderProofB();
    });
    document.getElementById("btn-proof-b-reset").addEventListener("click", () => {
      state.proofBStep = 1;
      renderProofB();
    });
    document.getElementById("concept-search").addEventListener("input", (e) => {
      renderConcepts(e.target.value);
    });
  }

  // ---------- Bootstrap ----------
  async function bootstrap() {
    initEventListeners();
    updateProtocolExplainer();
    renderProofA();
    renderProofB();
    renderConcepts();
    syncSimControlButtons();
    updateHeaderAndOverview();

    try {
      const health = await apiFetch("/api/health");
      const badge = document.getElementById("engine-health-text");
      const envBox = document.getElementById("overview-env-val");
      if (health.binary_exists) {
        badge.textContent = `C Engine Ready (${health.os})`;
        envBox.textContent = health.is_posix_native ? "Native POSIX OS" : "Windows (MSYS2 MinGW64 winpthreads)";
      } else {
        badge.textContent = "C Binary Missing (Run make)";
        envBox.textContent = "Not compiled";
        showAlert("Compiled C simulation binary not found. Run 'make' in project root.");
      }

      const runsResp = await apiFetch("/api/runs");
      state.runHistory = runsResp.runs || [];
      refreshRunsSelect();
      if (runsResp.last_comparison) renderComparison(runsResp.last_comparison);

      await loadBaseline();
      connectStream();
    } catch (err) {
      document.getElementById("engine-health-text").textContent = "Backend Offline";
      showAlert(`Cannot connect to Flask API (${err.message}). Start 'python api/app.py' on http://127.0.0.1:5000.`);
    }
  }

  window.addEventListener("DOMContentLoaded", bootstrap);
})();
