"""
Flask API Bridge for the Dining Philosophers OS Simulation Lab.

Strictly acts as a lightweight local communication layer between the frontend
and the compiled C POSIX simulation engine (backend/dp_sim).
All philosopher threads, fork synchronization, timings, and CSV logs execute in C.
"""

from __future__ import annotations

import json
import os
import platform
import queue
import re
import subprocess
import threading
import time
import uuid
from collections import deque
from pathlib import Path
from typing import Any

from flask import Flask, Response, jsonify, request, send_file, send_from_directory

BASE_DIR = Path(__file__).resolve().parent.parent
BACKEND_DIR = BASE_DIR / "backend"
FRONTEND_DIR = BASE_DIR / "frontend"
LOG_DIR = BASE_DIR / "data" / "logs"
LOG_DIR.mkdir(parents=True, exist_ok=True)

IS_WINDOWS = platform.system() == "Windows"
BINARY_PATH = BACKEND_DIR / ("dp_sim.exe" if IS_WINDOWS else "dp_sim")

# Evaluation-1 Report Reference Baseline (Historical Reference Data Only)
EVALUATION_1_BASELINE = {
    "source": "Evaluation-1 Report (OS-B8-PRJ-04, single-core measured mean of 3 x 1.5s runs, think<=200us, eat=200us)",
    "is_historical_reference": True,
    "rows": [
        {
            "n": 5,
            "hierarchy": {"total_meals": 11431, "min_meals": 2146, "max_meals": 2393, "mean_wait_ms": 0.239, "max_wait_ms": 3.01, "jain": 0.997, "ratio": round(2393 / 2146, 3), "throughput": round(11431 / 1.5, 1)},
            "chandy_misra": {"total_meals": 11176, "min_meals": 2235, "max_meals": 2236, "mean_wait_ms": 0.248, "max_wait_ms": 3.37, "jain": 1.000, "ratio": round(2236 / 2235, 3), "throughput": round(11176 / 1.5, 1)},
        },
        {
            "n": 10,
            "hierarchy": {"total_meals": 26495, "min_meals": 2571, "max_meals": 2726, "mean_wait_ms": 0.149, "max_wait_ms": 3.47, "jain": 1.000, "ratio": round(2726 / 2571, 3), "throughput": round(26495 / 1.5, 1)},
            "chandy_misra": {"total_meals": 22117, "min_meals": 2211, "max_meals": 2213, "mean_wait_ms": 0.263, "max_wait_ms": 1.94, "jain": 1.000, "ratio": round(2213 / 2211, 3), "throughput": round(22117 / 1.5, 1)},
        },
        {
            "n": 20,
            "hierarchy": {"total_meals": 50356, "min_meals": 2285, "max_meals": 2675, "mean_wait_ms": 0.186, "max_wait_ms": 2.53, "jain": 0.998, "ratio": round(2675 / 2285, 3), "throughput": round(50356 / 1.5, 1)},
            "chandy_misra": {"total_meals": 40702, "min_meals": 2034, "max_meals": 2037, "mean_wait_ms": 0.326, "max_wait_ms": 13.44, "jain": 1.000, "ratio": round(2037 / 2034, 3), "throughput": round(40702 / 1.5, 1)},
        },
        {
            "n": 40,
            "hierarchy": {"total_meals": 96218, "min_meals": 2174, "max_meals": 2623, "mean_wait_ms": 0.211, "max_wait_ms": 4.86, "jain": 0.998, "ratio": round(2623 / 2174, 3), "throughput": round(96218 / 1.5, 1)},
            "chandy_misra": {"total_meals": 84858, "min_meals": 2117, "max_meals": 2126, "mean_wait_ms": 0.286, "max_wait_ms": 3.37, "jain": 1.000, "ratio": round(2126 / 2117, 3), "throughput": round(84858 / 1.5, 1)},
        },
        {
            "n": 80,
            "hierarchy": {"total_meals": 153756, "min_meals": 1536, "max_meals": 2551, "mean_wait_ms": 0.362, "max_wait_ms": 6.48, "jain": 0.984, "ratio": round(2551 / 1536, 3), "throughput": round(153756 / 1.5, 1)},
            "chandy_misra": {"total_meals": 143380, "min_meals": 1777, "max_meals": 1811, "mean_wait_ms": 0.358, "max_wait_ms": 5.19, "jain": 1.000, "ratio": round(1811 / 1777, 3), "throughput": round(143380 / 1.5, 1)},
        },
    ],
}


def build_subprocess_env() -> dict[str, str]:
    """Include MSYS2 MinGW64 bin dir on Windows if present for winpthreads DLL."""
    env = os.environ.copy()
    if IS_WINDOWS:
        mingw_bin = r"C:\msys64\mingw64\bin"
        if os.path.isdir(mingw_bin) and mingw_bin not in env.get("PATH", ""):
            env["PATH"] = mingw_bin + os.pathsep + env.get("PATH", "")
    return env


def validate_sim_config(payload: dict[str, Any]) -> tuple[dict[str, Any] | None, str | None]:
    """Validate and normalize simulation parameters strictly."""
    if not isinstance(payload, dict):
        return None, "Request body must be a JSON object."

    algo = str(payload.get("algo", "hierarchy")).strip().lower()
    if algo in ("resource_hierarchy", "hierarchy"):
        algo = "hierarchy"
    elif algo in ("chandy_misra", "chandy-misra"):
        algo = "chandy_misra"
    else:
        return None, f"Unsupported algorithm '{algo}'. Choose 'hierarchy' or 'chandy_misra'."

    try:
        n = int(payload.get("num_philosophers", 5))
    except (TypeError, ValueError):
        return None, "num_philosophers must be an integer."
    if n < 2 or n > 120:
        return None, "num_philosophers must be between 2 and 120."

    mode = str(payload.get("mode", "duration")).strip().lower()
    if mode not in ("duration", "meals"):
        return None, "mode must be 'duration' or 'meals'."

    try:
        duration_ms = int(payload.get("duration_ms", 6000))
        target_meals = int(payload.get("target_meals", 10))
        think_us = int(payload.get("think_us", 180000))
        eat_us = int(payload.get("eat_us", 180000))
        random_think = 1 if bool(payload.get("random_think", True)) else 0
        starvation_ms = float(payload.get("starvation_threshold_ms", 800.0))
        snapshot_ms = int(payload.get("snapshot_ms", 65))
        max_log_events = int(payload.get("max_log_events", 50000))
        seed = int(payload.get("seed", 42))
    except (TypeError, ValueError):
        return None, "Numeric simulation parameter has invalid type."

    if mode == "duration" and (duration_ms < 50 or duration_ms > 300000):
        return None, "duration_ms must be between 50 and 300000 ms."
    if mode == "meals" and (target_meals < 1 or target_meals > 100000):
        return None, "target_meals must be between 1 and 100000."
    if think_us < 0 or think_us > 5000000 or eat_us < 0 or eat_us > 5000000:
        return None, "think_us and eat_us must be between 0 and 5000000 microseconds."
    if starvation_ms <= 0 or starvation_ms > 600000:
        return None, "starvation_threshold_ms must be between 0.001 and 600000 ms."
    if snapshot_ms < 25 or snapshot_ms > 1000:
        snapshot_ms = 65
    if max_log_events < 0 or max_log_events > 2000000:
        max_log_events = 50000
    if seed < 0:
        seed = 42

    return {
        "algo": algo,
        "num_philosophers": n,
        "mode": mode,
        "duration_ms": duration_ms,
        "target_meals": target_meals,
        "think_us": think_us,
        "eat_us": eat_us,
        "random_think": random_think,
        "starvation_threshold_ms": starvation_ms,
        "snapshot_ms": snapshot_ms,
        "max_log_events": max_log_events,
        "seed": seed,
    }, None


def build_cli_args(
    cfg: dict[str, Any],
    csv_path: Path,
    summary_path: Path,
    stream: bool = True,
    interactive: bool = True,
) -> list[str]:
    args = [
        str(BINARY_PATH),
        "--algo", cfg["algo"],
        "--philosophers", str(cfg["num_philosophers"]),
        "--mode", cfg["mode"],
        "--duration-ms", str(cfg["duration_ms"]),
        "--target-meals", str(cfg["target_meals"]),
        "--think-us", str(cfg["think_us"]),
        "--eat-us", str(cfg["eat_us"]),
        "--random-think", str(cfg["random_think"]),
        "--starvation-ms", str(cfg["starvation_threshold_ms"]),
        "--snapshot-ms", str(cfg["snapshot_ms"]),
        "--max-log-events", str(cfg["max_log_events"]),
        "--seed", str(cfg["seed"]),
        "--log-csv", str(csv_path),
        "--summary-json", str(summary_path),
    ]
    if stream:
        args.append("--stream")
    if interactive:
        args.append("--interactive")
    return args


class SimulationManager:
    """Manages the active C simulation subprocess and archived run records."""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._proc: subprocess.Popen[str] | None = None
        self._reader_thread: threading.Thread | None = None
        self._subscribers: list[queue.Queue[str]] = []

        self.status: str = "idle"  # idle | running | paused | stopping | completed | error
        self.run_id: str | None = None
        self.config: dict[str, Any] | None = None
        self.latest_snapshot: dict[str, Any] | None = None
        self.latest_summary: dict[str, Any] | None = None
        self.events: deque[dict[str, Any]] = deque(maxlen=6000)
        self.error_message: str | None = None
        self.csv_path: Path | None = None
        self.summary_path: Path | None = None
        self.last_comparison: dict[str, Any] | None = None
        self.run_history: list[dict[str, Any]] = []
        self._compare_busy: bool = False

    def _broadcast(self, event_name: str, data: dict[str, Any]) -> None:
        payload = f"event: {event_name}\ndata: {json.dumps(data)}\n\n"
        with self._lock:
            subs = list(self._subscribers)
        dead: list[queue.Queue[str]] = []
        for q in subs:
            try:
                if q.qsize() > 150:
                    try:
                        q.get_nowait()
                    except queue.Empty:
                        pass
                q.put_nowait(payload)
            except queue.Full:
                dead.append(q)
        if dead:
            with self._lock:
                for q in dead:
                    if q in self._subscribers:
                        self._subscribers.remove(q)

    def subscribe(self) -> queue.Queue[str]:
        q: queue.Queue[str] = queue.Queue(maxsize=200)
        with self._lock:
            self._subscribers.append(q)
            init_payload = self._build_status_unlocked()
        q.put_nowait(f"event: status\ndata: {json.dumps(init_payload)}\n\n")
        return q

    def unsubscribe(self, q: queue.Queue[str]) -> None:
        with self._lock:
            if q in self._subscribers:
                self._subscribers.remove(q)

    def _build_status_unlocked(self) -> dict[str, Any]:
        return {
            "status": self.status,
            "run_id": self.run_id,
            "config": self.config,
            "latest_snapshot": self.latest_snapshot,
            "summary": self.latest_summary,
            "error": self.error_message,
            "event_count": len(self.events),
            "csv_available": bool(self.csv_path and self.csv_path.exists()),
            "compare_busy": self._compare_busy,
        }

    def get_status(self) -> dict[str, Any]:
        with self._lock:
            return self._build_status_unlocked()

    def start(self, cfg: dict[str, Any]) -> tuple[dict[str, Any], int]:
        if not BINARY_PATH.exists():
            return {"error": f"Compiled C engine not found at {BINARY_PATH}. Run 'make' first."}, 500

        with self._lock:
            if self._proc is not None and self._proc.poll() is None:
                return {"error": "A simulation is already running. Stop it before starting another."}, 409
            if self._compare_busy:
                return {"error": "A benchmark comparison is currently executing."}, 409

            run_id = time.strftime("%Y%m%d_%H%M%S") + "_" + uuid.uuid4().hex[:6]
            csv_path = LOG_DIR / f"events_{run_id}.csv"
            summary_path = LOG_DIR / f"summary_{run_id}.json"

            cmd = build_cli_args(cfg, csv_path, summary_path, stream=True, interactive=True)
            try:
                proc = subprocess.Popen(
                    cmd,
                    stdin=subprocess.PIPE,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    text=True,
                    bufsize=1,
                    env=build_subprocess_env(),
                    cwd=str(BASE_DIR),
                )
            except OSError as exc:
                return {"error": f"Failed to start C engine: {exc}"}, 500

            self._proc = proc
            self.run_id = run_id
            self.config = cfg
            self.status = "running"
            self.latest_snapshot = None
            self.latest_summary = None
            self.error_message = None
            self.events.clear()
            self.csv_path = csv_path
            self.summary_path = summary_path

            reader = threading.Thread(
                target=self._read_process_output,
                args=(proc, run_id, csv_path, summary_path),
                daemon=True,
            )
            self._reader_thread = reader
            reader.start()

            status_data = self._build_status_unlocked()

        self._broadcast("status", status_data)
        return {"run_id": run_id, "status": "running", "config": cfg}, 200

    def _read_process_output(
        self,
        proc: subprocess.Popen[str],
        run_id: str,
        csv_path: Path,
        summary_path: Path,
    ) -> None:
        assert proc.stdout is not None
        try:
            for raw_line in proc.stdout:
                line = raw_line.strip()
                if not line:
                    continue
                try:
                    msg = json.loads(line)
                except json.JSONDecodeError:
                    continue

                mtype = msg.get("type")
                if mtype == "snapshot":
                    ev_batch = msg.get("events", [])
                    with self._lock:
                        if self.run_id != run_id:
                            continue
                        rmode = msg.get("run_mode")
                        if rmode in ("running", "paused", "stopping"):
                            self.status = rmode
                        self.latest_snapshot = msg
                        for ev in ev_batch:
                            self.events.append(ev)
                    self._broadcast("snapshot", msg)

                elif mtype == "control":
                    with self._lock:
                        if self.run_id == run_id:
                            act = msg.get("action")
                            if act == "paused":
                                self.status = "paused"
                            elif act == "resumed":
                                self.status = "running"
                            elif act == "stopping":
                                self.status = "stopping"
                    self._broadcast("control", msg)

                elif mtype == "complete":
                    msg["run_id"] = run_id
                    msg["csv_file"] = csv_path.name
                    msg["summary_file"] = summary_path.name
                    msg["recorded_at"] = time.strftime("%Y-%m-%d %H:%M:%S")
                    with self._lock:
                        if self.run_id == run_id:
                            self.latest_summary = msg
                            self.status = "completed"
                        self.run_history.insert(0, msg)
                        self.run_history = self.run_history[:40]
                    self._broadcast("complete", msg)

            rc = proc.wait(timeout=5)
            stderr_text = proc.stderr.read().strip() if proc.stderr else ""
            with self._lock:
                if self.run_id == run_id and self.status not in ("completed",):
                    if rc != 0:
                        self.status = "error"
                        self.error_message = stderr_text or f"C engine exited with code {rc}"
                    else:
                        self.status = "completed"
                self._proc = None
            self._broadcast("status", self.get_status())
        except Exception as exc:  # pragma: no cover - defensive runtime guard
            with self._lock:
                if self.run_id == run_id:
                    self.status = "error"
                    self.error_message = str(exc)
                self._proc = None
            self._broadcast("status", self.get_status())

    def send_command(self, cmd: str) -> tuple[dict[str, Any], int]:
        with self._lock:
            proc = self._proc
            if proc is None or proc.poll() is not None:
                return {"error": "No active simulation is running."}, 400
            if proc.stdin is None:
                return {"error": "Simulation control pipe is unavailable."}, 500
            try:
                proc.stdin.write(cmd + "\n")
                proc.stdin.flush()
            except OSError as exc:
                return {"error": f"Failed to send control command '{cmd}': {exc}"}, 500
            if cmd == "STOP":
                self.status = "stopping"
            elif cmd == "PAUSE":
                self.status = "paused"
            elif cmd == "RESUME":
                self.status = "running"
            status_data = self._build_status_unlocked()
        self._broadcast("status", status_data)
        return {"ok": True, "command": cmd, "status": status_data["status"]}, 200

    def reset(self) -> tuple[dict[str, Any], int]:
        proc_to_wait: subprocess.Popen[str] | None = None
        with self._lock:
            if self._proc is not None and self._proc.poll() is None:
                proc_to_wait = self._proc
                if proc_to_wait.stdin:
                    try:
                        proc_to_wait.stdin.write("STOP\n")
                        proc_to_wait.stdin.flush()
                    except OSError:
                        pass

        if proc_to_wait is not None:
            try:
                proc_to_wait.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc_to_wait.terminate()
                proc_to_wait.wait(timeout=2)

        with self._lock:
            self._proc = None
            self.status = "idle"
            self.run_id = None
            self.latest_snapshot = None
            self.latest_summary = None
            self.error_message = None
            self.events.clear()
            status_data = self._build_status_unlocked()

        self._broadcast("status", status_data)
        return {"ok": True, "status": "idle"}, 200

    def clear_events(self) -> dict[str, Any]:
        with self._lock:
            self.events.clear()
        return {"ok": True, "event_count": 0}

    def get_events(self, after_seq: int = 0, event_filter: str = "all", limit: int = 300) -> dict[str, Any]:
        with self._lock:
            items = [ev for ev in self.events if ev.get("seq", 0) > after_seq]
            dropped_note = (
                self.latest_snapshot.get("events_dropped", 0)
                if self.latest_snapshot
                else 0
            )

        if event_filter != "all":
            mapping = {
                "thread": {"THREAD_START", "THREAD_EXIT", "THINKING", "HUNGRY", "EATING"},
                "acquire": {"ACQUIRE_FORK"},
                "release": {"RELEASE_FORK", "DIRTY_FORK"},
                "waiting": {"WAITING", "HUNGRY"},
                "transfer": {"REQUEST_FORK", "CLEAN_FORK", "TRANSFER_FORK"},
                "error": {"ERROR"},
            }
            allowed = mapping.get(event_filter)
            if allowed:
                items = [ev for ev in items if ev.get("event_type") in allowed]

        if limit > 0 and len(items) > limit:
            items = items[-limit:]
        return {"events": items, "dropped": dropped_note}

    def run_comparison(self, payload: dict[str, Any]) -> tuple[dict[str, Any], int]:
        if not BINARY_PATH.exists():
            return {"error": f"Compiled C engine not found at {BINARY_PATH}."}, 500

        base_cfg, err = validate_sim_config({**payload, "algo": "hierarchy"})
        if err or base_cfg is None:
            return {"error": err or "Invalid configuration."}, 400

        try:
            repeats = int(payload.get("repeats", 1))
        except (TypeError, ValueError):
            return {"error": "repeats must be an integer."}, 400
        if repeats < 1 or repeats > 5:
            return {"error": "repeats must be between 1 and 5."}, 400

        with self._lock:
            if self._proc is not None and self._proc.poll() is None:
                return {"error": "Stop the active live simulation before running a benchmark comparison."}, 409
            if self._compare_busy:
                return {"error": "Another comparison is already running."}, 409
            self._compare_busy = True

        try:
            results: dict[str, list[dict[str, Any]]] = {"hierarchy": [], "chandy_misra": []}
            for algo in ("hierarchy", "chandy_misra"):
                for r in range(repeats):
                    cfg = {**base_cfg, "algo": algo, "seed": base_cfg["seed"] + r}
                    run_tag = f"cmp_{algo}_{time.strftime('%Y%m%d_%H%M%S')}_{uuid.uuid4().hex[:4]}"
                    csv_path = LOG_DIR / f"events_{run_tag}.csv"
                    sum_path = LOG_DIR / f"summary_{run_tag}.json"
                    cmd = build_cli_args(cfg, csv_path, sum_path, stream=False, interactive=False)
                    proc = subprocess.run(
                        cmd,
                        capture_output=True,
                        text=True,
                        timeout=60,
                        env=build_subprocess_env(),
                        cwd=str(BASE_DIR),
                    )
                    if proc.returncode != 0:
                        return {
                            "error": f"{algo} execution failed (exit {proc.returncode}): {proc.stderr.strip()}"
                        }, 500

                    summary_obj = json.loads(sum_path.read_text(encoding="utf-8"))
                    summary_obj["run_id"] = run_tag
                    summary_obj["csv_file"] = csv_path.name
                    summary_obj["summary_file"] = sum_path.name
                    summary_obj["recorded_at"] = time.strftime("%Y-%m-%d %H:%M:%S")
                    results[algo].append(summary_obj)

                    with self._lock:
                        self.run_history.insert(0, summary_obj)
                        self.run_history = self.run_history[:40]

            def aggregate(runs: list[dict[str, Any]]) -> dict[str, Any]:
                k = len(runs)
                last = runs[-1]
                valid_ratios = [x["max_min_ratio"] for x in runs if x.get("ratio_valid")]
                mean_ratio = round(sum(valid_ratios) / len(valid_ratios), 4) if valid_ratios else 0.0
                return {
                    "algo": last["algo"],
                    "repeats": k,
                    "num_philosophers": last["num_philosophers"],
                    "total_meals": round(sum(x["total_meals"] for x in runs) / k, 1),
                    "min_meals": round(sum(x["min_meals"] for x in runs) / k, 1),
                    "max_meals": round(sum(x["max_meals"] for x in runs) / k, 1),
                    "mean_wait_ms": round(sum(x["mean_wait_ms"] for x in runs) / k, 4),
                    "max_wait_ms": round(max(x["max_wait_ms"] for x in runs), 4),
                    "max_eat_gap_ms": round(max(x["max_eat_gap_ms"] for x in runs), 4),
                    "jains_fairness_index": round(sum(x["jains_fairness_index"] for x in runs) / k, 6),
                    "max_min_ratio": mean_ratio,
                    "ratio_valid": len(valid_ratios) == k,
                    "throughput_meals_per_sec": round(sum(x["throughput_meals_per_sec"] for x in runs) / k, 2),
                    "elapsed_sec": round(sum(x["elapsed_sec"] for x in runs) / k, 4),
                    "deadlock_detected": any(x["deadlock_detected"] for x in runs),
                    "all_philosophers_ate": all(x["all_philosophers_ate"] for x in runs),
                    "verification_status": (
                        "NOT VERIFIED" if any(x["verification_status"] == "NOT VERIFIED" for x in runs)
                        else ("WARNING" if any(x["verification_status"] == "WARNING" for x in runs) else "PASS")
                    ),
                    "per_philosopher": last["per_philosopher"],
                    "runs": runs,
                    "csv_file": last["csv_file"],
                }

            comparison = {
                "comparison_id": uuid.uuid4().hex[:8],
                "executed_at": time.strftime("%Y-%m-%d %H:%M:%S"),
                "config": base_cfg,
                "repeats": repeats,
                "hierarchy": aggregate(results["hierarchy"]),
                "chandy_misra": aggregate(results["chandy_misra"]),
            }
            with self._lock:
                self.last_comparison = comparison
            return comparison, 200
        except subprocess.TimeoutExpired:
            return {"error": "Comparison run timed out."}, 504
        except Exception as exc:
            return {"error": f"Comparison failed: {exc}"}, 500
        finally:
            with self._lock:
                self._compare_busy = False


manager = SimulationManager()
app = Flask(__name__, static_folder=str(FRONTEND_DIR), static_url_path="")


@app.route("/")
def index() -> Any:
    return send_from_directory(FRONTEND_DIR, "index.html")


@app.route("/api/health")
def api_health() -> Any:
    st = manager.get_status()
    return jsonify({
        "ok": True,
        "binary_exists": BINARY_PATH.exists(),
        "binary_path": str(BINARY_PATH),
        "os": platform.system(),
        "is_posix_native": not IS_WINDOWS,
        "posix_note": (
            "Running on Windows via MSYS2 MinGW64 winpthreads; prioritize Ubuntu/Kali Linux for native kernel POSIX scheduling."
            if IS_WINDOWS
            else "Running natively on POSIX OS."
        ),
        "status": st["status"],
    })


@app.route("/api/baseline")
def api_baseline() -> Any:
    return jsonify(EVALUATION_1_BASELINE)


@app.route("/api/sim/status")
def api_sim_status() -> Any:
    return jsonify(manager.get_status())


@app.route("/api/sim/start", methods=["POST"])
def api_sim_start() -> Any:
    payload = request.get_json(silent=True) or {}
    cfg, err = validate_sim_config(payload)
    if err or cfg is None:
        return jsonify({"error": err}), 400
    data, code = manager.start(cfg)
    return jsonify(data), code


@app.route("/api/sim/pause", methods=["POST"])
def api_sim_pause() -> Any:
    data, code = manager.send_command("PAUSE")
    return jsonify(data), code


@app.route("/api/sim/resume", methods=["POST"])
def api_sim_resume() -> Any:
    data, code = manager.send_command("RESUME")
    return jsonify(data), code


@app.route("/api/sim/step", methods=["POST"])
def api_sim_step() -> Any:
    payload = request.get_json(silent=True) or {}
    try:
        credits = max(1, min(20, int(payload.get("credits", 1))))
    except (TypeError, ValueError):
        credits = 1
    data, code = manager.send_command(f"STEP {credits}")
    return jsonify(data), code


@app.route("/api/sim/stop", methods=["POST"])
def api_sim_stop() -> Any:
    data, code = manager.send_command("STOP")
    return jsonify(data), code


@app.route("/api/sim/reset", methods=["POST"])
def api_sim_reset() -> Any:
    data, code = manager.reset()
    return jsonify(data), code


@app.route("/api/sim/events")
def api_sim_events() -> Any:
    after_seq = request.args.get("after_seq", default=0, type=int)
    event_filter = request.args.get("filter", default="all", type=str)
    limit = request.args.get("limit", default=300, type=int)
    return jsonify(manager.get_events(after_seq=after_seq, event_filter=event_filter, limit=limit))


@app.route("/api/sim/clear-logs", methods=["POST"])
def api_clear_logs() -> Any:
    return jsonify(manager.clear_events())


@app.route("/api/sim/stream")
def api_sim_stream() -> Response:
    sub_queue = manager.subscribe()

    def event_generator() -> Any:
        try:
            while True:
                try:
                    msg = sub_queue.get(timeout=15)
                    yield msg
                except queue.Empty:
                    yield ": keepalive\n\n"
        finally:
            manager.unsubscribe(sub_queue)

    return Response(
        event_generator(),
        mimetype="text/event-stream",
        headers={
            "Cache-Control": "no-cache",
            "X-Accel-Buffering": "no",
        },
    )


@app.route("/api/compare", methods=["POST"])
def api_compare() -> Any:
    payload = request.get_json(silent=True) or {}
    data, code = manager.run_comparison(payload)
    return jsonify(data), code


@app.route("/api/runs")
def api_runs() -> Any:
    with manager._lock:
        return jsonify({
            "runs": manager.run_history,
            "last_comparison": manager.last_comparison,
        })


def _safe_log_file(filename: str) -> Path | None:
    if not re.fullmatch(r"[A-Za-z0-9_.\-]+", filename):
        return None
    candidate = (LOG_DIR / filename).resolve()
    if candidate.parent != LOG_DIR.resolve() or not candidate.exists():
        return None
    return candidate


@app.route("/api/logs/csv")
def api_download_latest_csv() -> Any:
    filename = request.args.get("file", "")
    if filename:
        target = _safe_log_file(filename)
    else:
        with manager._lock:
            target = manager.csv_path
    if target is None or not target.exists():
        return jsonify({"error": "No CSV event log available yet. Run a simulation first."}), 404
    return send_file(target, mimetype="text/csv", as_attachment=True, download_name=target.name)


@app.route("/api/summary/download")
def api_download_summary() -> Any:
    with manager._lock:
        summary = manager.latest_summary
    if summary is None:
        return jsonify({"error": "No completed simulation summary available yet."}), 404
    return Response(
        json.dumps(summary, indent=2),
        mimetype="application/json",
        headers={"Content-Disposition": f"attachment; filename=dp_summary_{summary.get('run_id', 'latest')}.json"},
    )


if __name__ == "__main__":
    app.run(host="127.0.0.1", port=5000, threaded=True, debug=False)
