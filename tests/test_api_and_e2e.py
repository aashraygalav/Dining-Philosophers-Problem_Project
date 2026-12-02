"""End-to-end Flask API + C Simulation Engine integration tests."""

import json
import re
import sys
import threading
import time
from pathlib import Path
from werkzeug.serving import make_server

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "api"))
import app as api_module  # noqa: E402


def verify_html_integrity() -> None:
    html = (Path(__file__).resolve().parent.parent / "frontend" / "index.html").read_text(encoding="utf-8")
    ids = re.findall(r'id="([^"]+)"', html)
    dups = [x for x in set(ids) if ids.count(x) > 1]
    assert not dups, f"Duplicate HTML IDs: {dups}"
    fors = re.findall(r'for="([^"]+)"', html)
    missing_fors = [f for f in fors if f not in ids]
    assert not missing_fors, f"Broken label[for]: {missing_fors}"
    print(f"  [PASS] HTML integrity: {len(ids)} unique IDs, {len(fors)} valid label[for] links")


def verify_live_http_sse() -> None:
    import urllib.request

    srv = make_server("127.0.0.1", 5055, api_module.app, threaded=True)
    th = threading.Thread(target=srv.serve_forever, daemon=True)
    th.start()
    try:
        base = "http://127.0.0.1:5055"
        with urllib.request.urlopen(f"{base}/", timeout=5) as resp:
            assert resp.status == 200
        with urllib.request.urlopen(f"{base}/api/health", timeout=5) as resp:
            assert json.loads(resp.read().decode("utf-8"))["binary_exists"] is True

        req = urllib.request.Request(
            f"{base}/api/sim/start",
            data=json.dumps({
                "algo": "chandy_misra",
                "num_philosophers": 10,
                "mode": "meals",
                "target_meals": 4,
                "think_us": 12000,
                "eat_us": 12000,
                "snapshot_ms": 40,
            }).encode("utf-8"),
            headers={"Content-Type": "application/json"},
            method="POST",
        )
        with urllib.request.urlopen(req, timeout=5) as resp:
            assert resp.status == 200

        sse_events = []
        cur_evt = ""
        with urllib.request.urlopen(f"{base}/api/sim/stream", timeout=15) as stream_r:
            for raw_line in stream_r:
                line = raw_line.decode("utf-8").strip()
                if not line:
                    continue
                if line.startswith("event:"):
                    cur_evt = line.split(":", 1)[1].strip()
                elif line.startswith("data:"):
                    data = json.loads(line.split(":", 1)[1].strip())
                    sse_events.append((cur_evt, data))
                    if cur_evt == "complete":
                        break

        snap_evts = [d for t, d in sse_events if t == "snapshot"]
        comp_evts = [d for t, d in sse_events if t == "complete"]
        assert len(snap_evts) >= 1, "No SSE snapshots received"
        assert len(comp_evts) == 1, "No SSE completion event received"
        assert comp_evts[0]["invariant_violations"] == 0
        assert comp_evts[0]["min_meals"] == 4 and comp_evts[0]["max_meals"] == 4

        with urllib.request.urlopen(f"{base}/api/logs/csv", timeout=5) as resp:
            csv_text = resp.read().decode("utf-8")
            assert resp.status == 200 and "TRANSFER_FORK" in csv_text
        print(
            f"  [PASS] Live HTTP SSE stream: {len(snap_evts)} snapshots, "
            f"{comp_evts[0]['total_meals']} meals, CSV contains real TRANSFER_FORK events"
        )
    finally:
        srv.shutdown()


def run_api_tests() -> None:
    client = api_module.app.test_client()

    # 1. Index & static assets
    for path in ("/", "/style.css", "/app.js", "/simulator.js", "/charts.js"):
        r = client.get(path)
        assert r.status_code == 200, f"GET {path} returned {r.status_code}"
    print("  [PASS] Static frontend routes served (200 OK)")

    # 2. Health & Baseline
    health = client.get("/api/health").get_json()
    assert health["ok"] is True and health["binary_exists"] is True
    baseline = client.get("/api/baseline").get_json()
    assert baseline["is_historical_reference"] is True
    assert len(baseline["rows"]) == 5
    print("  [PASS] /api/health & /api/baseline verified")

    # 3. Validation error checks
    bad = client.post("/api/sim/start", json={"algo": "invalid", "num_philosophers": 5})
    assert bad.status_code == 400
    bad_n = client.post("/api/sim/start", json={"algo": "hierarchy", "num_philosophers": 999})
    assert bad_n.status_code == 400
    print("  [PASS] Invalid simulation config rejected cleanly (400)")

    # 4. Live simulation lifecycle: start -> pause -> step -> resume -> complete
    for algo in ("hierarchy", "chandy_misra"):
        start_r = client.post("/api/sim/start", json={
            "algo": algo,
            "num_philosophers": 10,
            "mode": "meals",
            "target_meals": 6,
            "think_us": 12000,
            "eat_us": 12000,
            "random_think": True,
            "starvation_threshold_ms": 500,
            "snapshot_ms": 40,
        })
        assert start_r.status_code == 200, start_r.get_json()

        time.sleep(0.1)
        assert client.post("/api/sim/pause").status_code == 200
        time.sleep(0.06)
        assert client.post("/api/sim/step", json={"credits": 2}).status_code == 200
        time.sleep(0.06)
        assert client.post("/api/sim/resume").status_code == 200

        deadline = time.monotonic() + 10.0
        final_status = None
        while time.monotonic() < deadline:
            st = client.get("/api/sim/status").get_json()
            if st["status"] == "completed":
                final_status = st
                break
            time.sleep(0.08)

        assert final_status is not None, f"{algo} did not complete within 10s"
        summary = final_status["summary"]
        assert summary["deadlock_detected"] is False
        assert summary["invariant_violations"] == 0
        assert summary["min_meals"] == 6 and summary["max_meals"] == 6

        ev_r = client.get("/api/sim/events?after_seq=0&limit=50").get_json()
        assert len(ev_r["events"]) > 0

        csv_r = client.get("/api/logs/csv")
        assert csv_r.status_code == 200 and b"seq,elapsed_ms,wall_time" in csv_r.data

        sum_r = client.get("/api/summary/download")
        assert sum_r.status_code == 200
        print(f"  [PASS] Live API lifecycle for {algo}: meals={summary['total_meals']}, jain={summary['jains_fairness_index']}, CSV & JSON downloadable")

    # 5. Head-to-head comparison endpoint (/api/compare)
    cmp_r = client.post("/api/compare", json={
        "num_philosophers": 20,
        "duration_ms": 350,
        "think_us": 200,
        "eat_us": 200,
        "repeats": 2,
        "starvation_threshold_ms": 50,
    })
    assert cmp_r.status_code == 200, cmp_r.get_json()
    cmp_data = cmp_r.get_json()
    assert cmp_data["hierarchy"]["deadlock_detected"] is False
    assert cmp_data["chandy_misra"]["deadlock_detected"] is False
    assert len(cmp_data["hierarchy"]["per_philosopher"]) == 20
    assert len(cmp_data["chandy_misra"]["per_philosopher"]) == 20
    print(
        f"  [PASS] /api/compare N=20: RH Jain={cmp_data['hierarchy']['jains_fairness_index']:.4f} "
        f"vs CM Jain={cmp_data['chandy_misra']['jains_fairness_index']:.4f}"
    )

    # 6. Reset endpoint
    assert client.post("/api/sim/reset").status_code == 200
    assert client.get("/api/sim/status").get_json()["status"] == "idle"
    print("  [PASS] /api/sim/reset returned to idle cleanly")


if __name__ == "__main__":
    print("=== Running Flask API + C Engine Integration Tests ===")
    verify_html_integrity()
    run_api_tests()
    verify_live_http_sse()
    print("\nALL API & INTEGRATION TESTS PASSED!")
