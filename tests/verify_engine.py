"""Automated verification suite for the compiled C Dining Philosophers engine."""

import csv
import json
import os
import platform
import subprocess
import sys
import time
from pathlib import Path

BASE_DIR = Path(__file__).resolve().parent.parent
BIN_NAME = "dp_sim.exe" if platform.system() == "Windows" else "dp_sim"
EXE = BASE_DIR / "backend" / BIN_NAME
LOG_DIR = BASE_DIR / "data" / "logs"
LOG_DIR.mkdir(parents=True, exist_ok=True)


def run_env() -> dict[str, str]:
    env = os.environ.copy()
    if platform.system() == "Windows":
        mingw = r"C:\msys64\mingw64\bin"
        if os.path.isdir(mingw) and mingw not in env.get("PATH", ""):
            env["PATH"] = mingw + os.pathsep + env.get("PATH", "")
    return env


def test_benchmark_sweeps() -> None:
    print("=== Sweep Verification (N = 5, 10, 20, 40, 80) ===")
    for algo in ("hierarchy", "chandy_misra"):
        for n in (5, 10, 20, 40, 80):
            csv_p = LOG_DIR / f"sample_{algo}_{n}.csv"
            sum_p = LOG_DIR / f"sample_{algo}_{n}.json"
            res = subprocess.run(
                [
                    str(EXE),
                    "--algo", algo,
                    "--philosophers", str(n),
                    "--mode", "duration",
                    "--duration-ms", "450",
                    "--think-us", "200",
                    "--eat-us", "200",
                    "--starvation-ms", "60",
                    "--max-log-events", "5000",
                    "--log-csv", str(csv_p),
                    "--summary-json", str(sum_p),
                ],
                capture_output=True,
                text=True,
                env=run_env(),
                check=True,
                timeout=30,
            )
            d = json.loads(res.stdout.strip())
            assert d["deadlock_detected"] is False, f"Deadlock in {algo} N={n}"
            assert d["invariant_violations"] == 0, f"Invariant violation in {algo} N={n}"
            assert d["all_philosophers_ate"] is True, f"Not all philosophers ate in {algo} N={n}"
            assert d["total_meals"] > 0
            assert len(d["per_philosopher"]) == n
            assert csv_p.exists() and csv_p.stat().st_size > 100
            with csv_p.open(encoding="utf-8") as fh:
                rows = list(csv.reader(fh))
                assert len(rows) > 10
                assert rows[0][0] == "seq"

            print(
                f"  {algo:13s} N={n:2d} | meals={d['total_meals']:6d} "
                f"| min={d['min_meals']:4d} max={d['max_meals']:4d} "
                f"| ratio={d['max_min_ratio']:.3f} | jain={d['jains_fairness_index']:.5f} "
                f"| mean_w={d['mean_wait_ms']:.3f}ms max_w={d['max_wait_ms']:.3f}ms "
                f"| status={d['verification_status']}"
            )


def test_interactive_controls() -> None:
    print("\n=== Interactive Control & Target-Meals Verification ===")
    for algo in ("hierarchy", "chandy_misra"):
        csv_p = LOG_DIR / f"interactive_{algo}_5.csv"
        proc = subprocess.Popen(
            [
                str(EXE),
                "--algo", algo,
                "--philosophers", "5",
                "--mode", "meals",
                "--target-meals", "12",
                "--think-us", "15000",
                "--eat-us", "15000",
                "--stream",
                "--interactive",
                "--snapshot-ms", "40",
                "--log-csv", str(csv_p),
            ],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            env=run_env(),
        )
        assert proc.stdin is not None
        time.sleep(0.12)
        proc.stdin.write("PAUSE\n")
        proc.stdin.flush()
        time.sleep(0.10)
        proc.stdin.write("STEP 2\n")
        proc.stdin.flush()
        time.sleep(0.12)
        proc.stdin.write("RESUME\n")
        proc.stdin.flush()
        out, err = proc.communicate(timeout=15)
        assert proc.returncode == 0, f"stderr: {err}"

        msgs = [json.loads(line) for line in out.strip().splitlines() if line.strip()]
        completes = [m for m in msgs if m.get("type") == "complete"]
        snapshots = [m for m in msgs if m.get("type") == "snapshot"]
        controls = [m for m in msgs if m.get("type") == "control"]
        assert len(completes) == 1
        assert len(snapshots) >= 2
        assert len(controls) >= 3
        comp = completes[0]
        assert comp["invariant_violations"] == 0
        assert comp["min_meals"] == 12 and comp["max_meals"] == 12
        assert comp["deadlock_detected"] is False
        print(
            f"  {algo:13s} | snapshots={len(snapshots)} controls={len(controls)} "
            f"| min={comp['min_meals']} max={comp['max_meals']} inv={comp['invariant_violations']}"
        )


def test_early_stop() -> None:
    print("\n=== Cooperative Early-Stop Verification ===")
    for algo in ("hierarchy", "chandy_misra"):
        proc = subprocess.Popen(
            [
                str(EXE),
                "--algo", algo,
                "--philosophers", "10",
                "--mode", "duration",
                "--duration-ms", "15000",
                "--think-us", "200000",
                "--eat-us", "200000",
                "--stream",
                "--interactive",
                "--snapshot-ms", "40",
            ],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            env=run_env(),
        )
        assert proc.stdin is not None
        time.sleep(0.25)
        t0 = time.monotonic()
        proc.stdin.write("STOP\n")
        proc.stdin.flush()
        out, err = proc.communicate(timeout=5)
        dt = time.monotonic() - t0
        assert proc.returncode == 0, f"stderr: {err}"
        msgs = [json.loads(line) for line in out.strip().splitlines() if line.strip()]
        comp = [m for m in msgs if m.get("type") == "complete"][0]
        assert comp["invariant_violations"] == 0
        assert dt < 1.5, f"Stop took too long: {dt:.2f}s"
        print(f"  {algo:13s} | stopped cleanly in {dt * 1000:.1f} ms | inv={comp['invariant_violations']}")


if __name__ == "__main__":
    if not EXE.exists():
        print(f"Binary not found at {EXE}", file=sys.stderr)
        sys.exit(1)
    test_benchmark_sweeps()
    test_interactive_controls()
    test_early_stop()
    print("\nALL C ENGINE CHECKS PASSED!")
